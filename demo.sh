#!/bin/bash
# Runs every test inside the sandbox, one after another.
# Usage: sudo ./demo.sh

if [ "$(id -u)" -ne 0 ]; then
    echo "Please run with sudo: sudo ./demo.sh"
    exit 1
fi

run() {
    echo
    echo "=================================================================="
    echo "  $1"
    echo "  \$ sudo ./sandbox ${*:2}"
    echo "=================================================================="
    ./sandbox "${@:2}"
}

run "1. Hello: what does the world look like inside?" @ /tests/hello
run "2. Fork bomb: stopped by the process limit"      --pids 20 @ /tests/fork_bomb
run "3. Memory hog: killed by the memory limit"       --mem 50 @ /tests/memory_hog
run "4. Infinite loop: killed by the time limit"      --time 3 --cpu 50 @ /tests/infinite_loop
run "5. Evil system calls: blocked"                   @ /tests/evil_syscalls
run "6. Shell commands inside the sandbox"            @ /bin/sh -c "hostname; whoami; ps; ls /"
