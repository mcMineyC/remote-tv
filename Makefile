CXX := clang++
SDK ?= $(shell if test -d ../JellyfinTV/vendor/sdk/iPhoneOS9.3.sdk && ! test -d vendor/sdk/iPhoneOS9.3.sdk; then echo ../JellyfinTV/vendor/sdk/iPhoneOS9.3.sdk; else echo vendor/sdk/iPhoneOS9.3.sdk; fi)
DEVICE_TARGET := build/remote-tv-armv7
HOST_TARGET := build/remote-tv-host
DEVICE_FLAGS := -target armv7-apple-ios8.0 -isysroot $(SDK) -miphoneos-version-min=8.0 \
                -isystem $(SDK)/usr/include/c++/4.2.1 -std=c++11 -stdlib=libstdc++ \
                -O2 -Wall -Wextra -Wpedantic -lc++abi -Wl,-undefined,dynamic_lookup
HOST_FLAGS := -std=c++11 -O2 -Wall -Wextra -Wpedantic

all: $(DEVICE_TARGET)

$(DEVICE_TARGET): remote.cpp
	@test -d "$(SDK)" || (echo "iPhoneOS SDK missing: $(SDK) (run tools/setup-sdk.sh)" >&2; exit 1)
	mkdir -p build
	$(CXX) $(DEVICE_FLAGS) remote.cpp -o $@

$(HOST_TARGET): remote.cpp
	mkdir -p build
	$(CXX) $(HOST_FLAGS) remote.cpp -o $@

host: $(HOST_TARGET)

install: $(DEVICE_TARGET)
	@test -n "$(IP)" || (echo "usage: make install IP=<apple-tv-ip>" >&2; exit 1)
	tools/install.sh "$(IP)"

clean:
	rm -rf build

.PHONY: all host install clean
