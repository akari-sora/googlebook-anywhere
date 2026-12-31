#!/bin/bash
# Install gcc the way a Terminal user would, timed. Run as droid.
now() { date +%s.%N; }
t0=$(now); sudo apt-get update -q 2>&1 | tail -1; t1=$(now)
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q gcc 2>&1 | tail -1; t2=$(now)
python3 -c "print('apt_update_s', round($t1-$t0, 1), 'apt_install_gcc_s', round($t2-$t1, 1))"
gcc --version | head -1
