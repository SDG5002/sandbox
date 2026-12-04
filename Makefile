# Build everything:   make
# Then run the demo:  sudo ./demo.sh

CXX      = g++
CXXFLAGS = -std=c++17 -Wall -O2
TESTS    = hello fork_bomb memory_hog infinite_loop evil_syscalls

all: sandbox rootfs tests

# The sandbox itself (needs libseccomp-dev)
sandbox: src/sandbox.cpp
	$(CXX) $(CXXFLAGS) src/sandbox.cpp -o sandbox -lseccomp

# Download the tiny Alpine Linux file system (only the first time)
rootfs:
	./setup_rootfs.sh

# Test programs are built "static" (no shared libraries needed),
# then copied into rootfs/tests so they can run inside the sandbox.
tests: rootfs
	mkdir -p rootfs/tests
	for t in $(TESTS); do \
		$(CXX) -static -O0 tests/$$t.cpp -o rootfs/tests/$$t || exit 1; \
	done
	chmod -R 755 rootfs/tests

clean:
	rm -f sandbox
	rm -rf rootfs/tests

# Also delete the downloaded rootfs
distclean: clean
	rm -rf rootfs

.PHONY: all tests clean distclean
