#include <CommonCrypto/CommonDigest.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <errno.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

const char* const kCommandPath = "/var/mobile/Library/Caches/jfcmd";
const char* const kDonePath = "/var/mobile/Library/Caches/jfcmd.done";
const char* const kDebugFlagPath = "/var/mobile/Library/Caches/jfdebug";
const char* const kScreenshotPath = "/var/mobile/Library/Caches/jfsnap.jpg";
const char* const kWebSocketGUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
const size_t kMaxHTTPHeader = 16384;
const size_t kMaxWebSocketMessage = 1024;
const size_t kMaxScreenshotBytes = 32 * 1024 * 1024;

volatile sig_atomic_t gRunning = 1;
volatile sig_atomic_t gListenSocket = -1;
pthread_mutex_t gClientsMutex = PTHREAD_MUTEX_INITIALIZER;
std::set<int> gClientSockets;

class LockGuard {
public:
    explicit LockGuard(pthread_mutex_t* mutex) : mutex_(mutex) {
        pthread_mutex_lock(mutex_);
    }
    ~LockGuard() { pthread_mutex_unlock(mutex_); }
private:
    pthread_mutex_t* mutex_;
};

struct Options {
    std::string listen = ":8080";
    std::string webPage = "/usr/local/share/remotetv/index.html";
};

struct HTTPRequest {
    std::string method;
    std::string target;
    std::map<std::string, std::string> headers;
};

struct CommandResult {
    bool ok;
    std::string imageURL;
    std::string error;
};

void handleSignal(int) {
    gRunning = 0;
    int fd = gListenSocket;
    if (fd >= 0) {
        close(fd);
        gListenSocket = -1;
    }
}

std::string trim(const std::string& value) {
    size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

std::string jsonEscape(const std::string& value) {
    std::ostringstream out;
    for (unsigned char ch : value) {
        switch (ch) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (ch < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out << "\\u00" << hex[ch >> 4] << hex[ch & 0x0f];
                } else {
                    out << static_cast<char>(ch);
                }
        }
    }
    return out.str();
}

bool parseOptions(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: remote-tv [--listen :8080]"
                         " [--web /usr/local/share/remotetv/index.html]\n";
            return false;
        }
        if (i + 1 >= argc) {
            std::cerr << "Missing value for " << arg << "\n";
            return false;
        }
        std::string value = argv[++i];
        if (arg == "--listen") options.listen = value;
        else if (arg == "--web") options.webPage = value;
        else {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }
    }
    return true;
}

bool parseListenAddress(const std::string& address, std::string& host, std::string& port) {
    if (address.empty()) return false;
    if (address[0] == ':') {
        host.clear();
        port = address.substr(1);
    } else {
        size_t colon = address.rfind(':');
        if (colon == std::string::npos) return false;
        host = address.substr(0, colon);
        port = address.substr(colon + 1);
    }
    if (port.empty()) return false;
    for (unsigned char ch : port) {
        if (!std::isdigit(ch)) return false;
    }
    int number = std::atoi(port.c_str());
    return number > 0 && number <= 65535;
}

int makeListener(const std::string& address) {
    std::string host, port;
    if (!parseListenAddress(address, host, port)) {
        std::cerr << "Invalid listen address: " << address << "\n";
        return -1;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* results = nullptr;
    int gai = getaddrinfo(host.empty() ? nullptr : host.c_str(), port.c_str(), &hints, &results);
    if (gai != 0) {
        std::cerr << "Resolve listen address: " << gai_strerror(gai) << "\n";
        return -1;
    }
    int listener = -1;
    for (addrinfo* item = results; item; item = item->ai_next) {
        listener = socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (listener < 0) continue;
        int yes = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        if (bind(listener, item->ai_addr, item->ai_addrlen) == 0 &&
            listen(listener, 32) == 0) break;
        close(listener);
        listener = -1;
    }
    freeaddrinfo(results);
    if (listener < 0) std::cerr << "Could not bind " << address << ": " << strerror(errno) << "\n";
    return listener;
}

bool sendAll(int fd, const void* data, size_t length) {
    const char* bytes = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < length) {
        ssize_t result = send(fd, bytes + sent, length - sent, 0);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        sent += static_cast<size_t>(result);
    }
    return true;
}

bool readExact(int fd, void* data, size_t length) {
    char* bytes = static_cast<char*>(data);
    size_t received = 0;
    while (received < length) {
        ssize_t result = recv(fd, bytes + received, length - received, 0);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        received += static_cast<size_t>(result);
    }
    return true;
}

std::string readHTTPHeader(int fd) {
    std::string request;
    char buffer[2048];
    while (request.size() < kMaxHTTPHeader) {
        ssize_t count = recv(fd, buffer, sizeof(buffer), 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return "";
        request.append(buffer, static_cast<size_t>(count));
        size_t end = request.find("\r\n\r\n");
        if (end != std::string::npos) {
            request.resize(end + 4);
            return request;
        }
    }
    return "";
}

bool parseHTTPRequest(const std::string& raw, HTTPRequest& request) {
    std::istringstream input(raw);
    std::string line;
    if (!std::getline(input, line)) return false;
    std::istringstream first(trim(line));
    if (!(first >> request.method >> request.target)) return false;
    while (std::getline(input, line)) {
        line = trim(line);
        if (line.empty()) break;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        request.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    return true;
}

bool sendHTTP(int fd, int status, const std::string& contentType, const std::string& body,
              const std::string& extraHeaders = "") {
    const char* reason = status == 200 ? "OK" : status == 403 ? "Forbidden" :
                         status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" :
                         status == 426 ? "Upgrade Required" : "Bad Request";
    std::ostringstream header;
    header << "HTTP/1.1 " << status << " " << reason << "\r\n"
           << "Content-Type: " << contentType << "\r\n"
           << "Content-Length: " << body.size() << "\r\n"
           << "Connection: close\r\n"
           << "X-Content-Type-Options: nosniff\r\n"
           << "Referrer-Policy: no-referrer\r\n"
           << "Content-Security-Policy: default-src 'self'; connect-src 'self' ws: wss:; "
              "script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data:\r\n"
           << extraHeaders << "\r\n";
    std::string response = header.str();
    return sendAll(fd, response.data(), response.size()) && sendAll(fd, body.data(), body.size());
}

bool readFile(const std::string& path, size_t limit, std::string& contents) {
    std::ifstream input(path.c_str(), std::ios::binary);
    if (!input) return false;
    std::ostringstream output;
    output << input.rdbuf();
    contents = output.str();
    return contents.size() <= limit;
}

bool writeAll(int fd, const void* data, size_t length) {
    const char* bytes = static_cast<const char*>(data);
    size_t written = 0;
    while (written < length) {
        ssize_t result = write(fd, bytes + written, length - written);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        written += static_cast<size_t>(result);
    }
    return true;
}

bool writeAtomically(const std::string& path, const std::string& contents) {
    std::string temporary = path + ".tmp";
    int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    bool ok = writeAll(fd, contents.data(), contents.size());
    if (fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (!ok || rename(temporary.c_str(), path.c_str()) != 0) {
        unlink(temporary.c_str());
        return false;
    }
    return true;
}

std::string base64(const unsigned char* input, size_t length) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve(((length + 2) / 3) * 4);
    for (size_t i = 0; i < length; i += 3) {
        uint32_t value = static_cast<uint32_t>(input[i]) << 16;
        if (i + 1 < length) value |= static_cast<uint32_t>(input[i + 1]) << 8;
        if (i + 2 < length) value |= input[i + 2];
        result.push_back(alphabet[(value >> 18) & 63]);
        result.push_back(alphabet[(value >> 12) & 63]);
        result.push_back(i + 1 < length ? alphabet[(value >> 6) & 63] : '=');
        result.push_back(i + 2 < length ? alphabet[value & 63] : '=');
    }
    return result;
}

std::string websocketAccept(const std::string& key) {
    std::string input = key + kWebSocketGUID;
    unsigned char digest[CC_SHA1_DIGEST_LENGTH];
    CC_SHA1(input.data(), static_cast<CC_LONG>(input.size()), digest);
    return base64(digest, sizeof(digest));
}

bool sendWebSocketFrame(int fd, uint8_t opcode, const std::string& payload) {
    std::vector<unsigned char> frame;
    frame.reserve(payload.size() + 10);
    frame.push_back(static_cast<unsigned char>(0x80 | opcode));
    if (payload.size() < 126) {
        frame.push_back(static_cast<unsigned char>(payload.size()));
    } else if (payload.size() <= 0xffff) {
        frame.push_back(126);
        frame.push_back(static_cast<unsigned char>((payload.size() >> 8) & 0xff));
        frame.push_back(static_cast<unsigned char>(payload.size() & 0xff));
    } else {
        frame.push_back(127);
        uint64_t length = payload.size();
        for (int i = 7; i >= 0; --i) frame.push_back(static_cast<unsigned char>(length >> (i * 8)));
    }
    frame.insert(frame.end(), payload.begin(), payload.end());
    return sendAll(fd, frame.data(), frame.size());
}

bool sendWebSocketJSON(int fd, const std::string& command, const CommandResult& result) {
    std::ostringstream json;
    json << "{\"type\":\"result\",\"command\":\"" << jsonEscape(command) << "\",\"ok\":"
         << (result.ok ? "true" : "false");
    if (!result.imageURL.empty()) json << ",\"imageUrl\":\"" << jsonEscape(result.imageURL) << "\"";
    if (!result.error.empty()) json << ",\"error\":\"" << jsonEscape(result.error) << "\"";
    json << "}";
    return sendWebSocketFrame(fd, 0x1, json.str());
}

bool validOrigin(const HTTPRequest& request) {
    auto origin = request.headers.find("origin");
    if (origin == request.headers.end()) return true;
    auto host = request.headers.find("host");
    return host != request.headers.end() && origin->second == "http://" + host->second;
}

std::string parseCommand(const std::string& message) {
    std::string command = trim(message);
    if (!command.empty() && command[0] == '{') {
        size_t key = command.find("\"command\"");
        if (key == std::string::npos) return "";
        size_t colon = command.find(':', key + 9);
        if (colon == std::string::npos) return "";
        size_t quote = command.find('"', colon + 1);
        if (quote == std::string::npos) return "";
        size_t end = command.find('"', quote + 1);
        if (end == std::string::npos) return "";
        command = command.substr(quote + 1, end - quote - 1);
    }
    command = lower(trim(command));
    static const char* allowed[] = {
        "up", "down", "left", "right", "menu", "playpause", "select", "cap"
    };
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i) {
        if (command == allowed[i]) return command;
    }
    return "";
}

class DebugChannel {
public:
    DebugChannel() : initialized_(false) {}

    bool initialize(std::string& error) {
        int fd = open(kDebugFlagPath, O_WRONLY | O_CREAT, 0644);
        if (fd < 0) {
            error = std::string("create JellyfinTV debug flag: ") + strerror(errno);
            return false;
        }
        close(fd);
        initialized_ = true;
        return true;
    }

    CommandResult execute(const std::string& command, const std::string& imageURL) {
        LockGuard lock(&mutex_);
        if (!initialized_) return {false, "", "debug channel unavailable"};

        const std::string action = actionFor(command);
        if (action.empty()) return {false, "", "unsupported command"};
        if (command == "cap") unlink(kScreenshotPath);
        unlink(kDonePath);
        unlink(kCommandPath);
        if (!writeAtomically(kCommandPath, action + "\n")) {
            return {false, "", std::string("write JellyfinTV command: ") + strerror(errno)};
        }

        bool completed = false;
        for (int i = 0; i < 650; ++i) {
            if (access(kDonePath, F_OK) == 0) {
                completed = true;
                break;
            }
            usleep(100000);
        }
        if (!completed) {
            return {false, "", "timed out waiting for JellyfinTV debug handler"};
        }
        if (command != "cap") return {true, "", ""};

        std::string jpeg;
        if (!readFile(kScreenshotPath, kMaxScreenshotBytes, jpeg) ||
            jpeg.size() < 3 || static_cast<unsigned char>(jpeg[0]) != 0xff ||
            static_cast<unsigned char>(jpeg[1]) != 0xd8 ||
            static_cast<unsigned char>(jpeg[2]) != 0xff) {
            return {false, "", "JellyfinTV did not produce a valid screencap"};
        }
        return {true, imageURL, ""};
    }

private:
    static std::string actionFor(const std::string& command) {
        if (command == "up") return "key 3";
        if (command == "down") return "key 4";
        if (command == "select") return "key 5";
        if (command == "left") return "key 6";
        if (command == "right") return "key 7";
        if (command == "menu") return "key 1";
        if (command == "playpause") return "key 10";
        if (command == "cap") return "snap";
        return "";
    }

    bool initialized_;
    pthread_mutex_t mutex_ = PTHREAD_MUTEX_INITIALIZER;
};

bool parseWebSocketFrame(int fd, uint8_t& opcode, std::string& payload) {
    unsigned char header[2];
    if (!readExact(fd, header, sizeof(header))) return false;
    bool finalFrame = (header[0] & 0x80) != 0;
    opcode = header[0] & 0x0f;
    bool masked = (header[1] & 0x80) != 0;
    uint64_t length = header[1] & 0x7f;
    if (!finalFrame || !masked) return false;
    if (length == 126) {
        unsigned char extended[2];
        if (!readExact(fd, extended, sizeof(extended))) return false;
        length = (static_cast<uint64_t>(extended[0]) << 8) | extended[1];
    } else if (length == 127) {
        unsigned char extended[8];
        if (!readExact(fd, extended, sizeof(extended))) return false;
        length = 0;
        for (unsigned char byte : extended) length = (length << 8) | byte;
    }
    if (length > kMaxWebSocketMessage) return false;
    unsigned char mask[4];
    if (!readExact(fd, mask, sizeof(mask))) return false;
    payload.resize(static_cast<size_t>(length));
    if (length && !readExact(fd, &payload[0], payload.size())) return false;
    for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i % 4];
    return true;
}

void serveWebSocket(int fd, const HTTPRequest& request, DebugChannel& debug) {
    if (!validOrigin(request)) {
        sendHTTP(fd, 403, "text/plain; charset=utf-8", "origin not allowed");
        return;
    }
    auto key = request.headers.find("sec-websocket-key");
    auto upgrade = request.headers.find("upgrade");
    if (key == request.headers.end() || upgrade == request.headers.end() ||
        lower(upgrade->second) != "websocket") {
        sendHTTP(fd, 426, "text/plain; charset=utf-8", "websocket upgrade required",
                 "Upgrade: websocket\r\n");
        return;
    }
    std::string response =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + websocketAccept(key->second) + "\r\n\r\n";
    if (!sendAll(fd, response.data(), response.size())) return;
    timeval noTimeout{0, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &noTimeout, sizeof(noTimeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &noTimeout, sizeof(noTimeout));

    for (;;) {
        uint8_t opcode = 0;
        std::string payload;
        if (!parseWebSocketFrame(fd, opcode, payload)) return;
        if (opcode == 0x8) {
            sendWebSocketFrame(fd, 0x8, "");
            return;
        }
        if (opcode == 0x9) {
            if (!sendWebSocketFrame(fd, 0xA, payload)) return;
            continue;
        }
        if (opcode != 0x1) continue;
        std::string command = parseCommand(payload);
        if (command.empty()) {
            if (!sendWebSocketJSON(fd, "", {false, "", "unsupported command"})) return;
            continue;
        }
        std::string imageURL;
        if (command == "cap") {
            auto host = request.headers.find("host");
            if (host == request.headers.end()) {
                sendWebSocketJSON(fd, command, {false, "", "missing Host header"});
                continue;
            }
            imageURL = "http://" + host->second + "/captures/latest.jpg";
        }
        CommandResult result = debug.execute(command, imageURL);
        if (!sendWebSocketJSON(fd, command, result)) return;
    }
}

void serveHTTP(int fd, const HTTPRequest& request, const Options& options, DebugChannel& debug) {
    if (request.method != "GET") {
        sendHTTP(fd, 405, "text/plain; charset=utf-8", "method not allowed");
        return;
    }
    std::string target = request.target.substr(0, request.target.find('?'));
    if (target == "/ws") {
        serveWebSocket(fd, request, debug);
        return;
    }
    if (target == "/") {
        std::string page;
        if (!readFile(options.webPage, 1024 * 1024, page)) {
            sendHTTP(fd, 500, "text/plain; charset=utf-8", "remote page unavailable");
            return;
        }
        sendHTTP(fd, 200, "text/html; charset=utf-8", page);
        return;
    }
    if (target == "/captures/latest.jpg") {
        std::string image;
        if (!readFile(kScreenshotPath, kMaxScreenshotBytes, image)) {
            sendHTTP(fd, 404, "text/plain; charset=utf-8", "no screencap yet");
            return;
        }
        sendHTTP(fd, 200, "image/jpeg", image, "Cache-Control: no-store\r\n");
        return;
    }
    sendHTTP(fd, 404, "text/plain; charset=utf-8", "not found");
}

void handleClient(int fd, const Options& options, DebugChannel& debug) {
    timeval timeout{10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    std::string raw = readHTTPHeader(fd);
    HTTPRequest request;
    if (!raw.empty() && parseHTTPRequest(raw, request)) {
        serveHTTP(fd, request, options, debug);
    } else if (!raw.empty()) {
        sendHTTP(fd, 400, "text/plain; charset=utf-8", "bad request");
    }
    shutdown(fd, SHUT_RDWR);
    close(fd);
    LockGuard lock(&gClientsMutex);
    gClientSockets.erase(fd);
}

struct ClientContext {
    int fd;
    const Options* options;
    DebugChannel* debug;
};

void* clientThread(void* rawContext) {
    ClientContext* context = static_cast<ClientContext*>(rawContext);
    handleClient(context->fd, *context->options, *context->debug);
    delete context;
    return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, options)) {
        return argc > 1 && (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h") ? 0 : 2;
    }
    std::ifstream page(options.webPage.c_str());
    if (!page) {
        std::cerr << "Could not read web page: " << options.webPage << "\n";
        return 1;
    }
    page.close();

    DebugChannel debug;
    std::string error;
    if (!debug.initialize(error)) {
        std::cerr << error << "\n";
        return 1;
    }

    int listener = makeListener(options.listen);
    if (listener < 0) return 1;
    gListenSocket = listener;
    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);
    std::vector<pthread_t> workers;

    std::cout << "Remote page: http://" << options.listen << "/\n"
              << "JellyfinTV debug channel enabled via " << kDebugFlagPath << "\n"
              << "Warning: HTTP and WebSocket are unencrypted; use only on a trusted network\n"
              << std::flush;
    while (gRunning) {
        sockaddr_storage peer{};
        socklen_t peerLength = sizeof(peer);
        int client = accept(listener, reinterpret_cast<sockaddr*>(&peer), &peerLength);
        if (client < 0) {
            if (errno == EINTR) continue;
            if (!gRunning || errno == EBADF || errno == EINVAL) break;
            std::cerr << "Accept failed: " << strerror(errno) << "\n";
            continue;
        }
        int yes = 1;
        setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
        {
            LockGuard lock(&gClientsMutex);
            gClientSockets.insert(client);
        }
        ClientContext* context = new (std::nothrow) ClientContext{client, &options, &debug};
        pthread_t worker;
        if (!context || pthread_create(&worker, nullptr, clientThread, context) != 0) {
            delete context;
            shutdown(client, SHUT_RDWR);
            close(client);
            LockGuard lock(&gClientsMutex);
            gClientSockets.erase(client);
            continue;
        }
        workers.push_back(worker);
    }

    {
        LockGuard lock(&gClientsMutex);
        for (int client : gClientSockets) shutdown(client, SHUT_RDWR);
    }
    for (size_t i = 0; i < workers.size(); ++i) {
        pthread_join(workers[i], nullptr);
    }
    if (gListenSocket >= 0) close(gListenSocket);
    gListenSocket = -1;
    return 0;
}
