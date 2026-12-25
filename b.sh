#!/bin/bash
# build.ps1 with short output: errors, warnings and test results
cd "$(dirname "$0")"; powershell -ExecutionPolicy Bypass -File build.ps1 "$@" > build/last.log 2>&1; r=$?
grep -E "error|warning|FAIL|failures|passed|Failed|tests |fps|refused|not tested|Skipped| read$" build/last.log | sort -u | cut -c1-230 | head -${LINES_MAX:-40}; exit $r
