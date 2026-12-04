// memory_hog.cpp - grabs memory 10 MB at a time, forever.
// Inside the sandbox, the cgroup memory limit kills it.
#include <iostream>
#include <cstdlib>
#include <cstring>
using namespace std;

int main() {
    const int BLOCK = 10 * 1024 * 1024;   // 10 MB
    int totalMB = 0;

    while (true) {
        char* block = (char*) malloc(BLOCK);
        if (block == nullptr) {
            cout << "malloc failed at " << totalMB << " MB" << endl;
            return 1;
        }
        memset(block, 1, BLOCK);   // touch the memory so it is REALLY used
        totalMB += 10;
        cout << "using " << totalMB << " MB" << endl;

        // Safety stop, in case you run this outside the sandbox.
        if (totalMB >= 2000) {
            cout << "Got 2 GB and nobody stopped me - no limit is active!" << endl;
            return 1;
        }
    }
}
