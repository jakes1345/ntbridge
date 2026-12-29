#!/usr/bin/env bash
set -euo pipefail

NTRUN="./build/ntrun"
PASS=0
FAIL=0

pass() { printf '  [PASS] %s\n' "$1"; PASS=$((PASS + 1)); }
fail() { printf '  [FAIL] %s\n' "$1"; FAIL=$((FAIL + 1)); }

echo "=== NTBridge Host Info ==="
"$NTRUN" --info

echo ""
echo "=== Verify PE32+ Windows Executables ==="
if command -v file >/dev/null 2>&1; then
    ft="$(file build/tests/hello.exe)"
    echo "  $ft"
    if [[ "$ft" == *"PE32+ executable"* && "$ft" == *"MS Windows"* ]]; then
        pass "hello.exe is a genuine PE32+ Windows x64 binary"
    else
        fail "hello.exe is not a PE32+ Windows binary"
    fi
fi

echo ""
echo "=== Import Table Inspection (hello.exe) ==="
"$NTRUN" --imports build/tests/hello.exe

echo ""
echo "=== Running Test Suite ==="

if "$NTRUN" build/tests/hello.exe ntbridge "quoted arg" >/tmp/nt_hello.out 2>&1; then
    cat /tmp/nt_hello.out
    if grep -q "atexit callback ran" /tmp/nt_hello.out && grep -q "\[hello\] PASS" /tmp/nt_hello.out; then
        pass "hello.exe"
    else
        fail "hello.exe missing expected output"
    fi
else
    cat /tmp/nt_hello.out
    fail "hello.exe exited non-zero"
fi

if "$NTRUN" --force-reloc build/tests/hello.exe ntbridge >/tmp/nt_hello_rel.out 2>&1; then
    pass "hello.exe (--force-reloc)"
else
    cat /tmp/nt_hello_rel.out
    fail "hello.exe (--force-reloc)"
fi

if "$NTRUN" build/tests/fileio.exe; then
    pass "fileio.exe"
else
    fail "fileio.exe"
fi

if "$NTRUN" build/tests/threads.exe; then
    pass "threads.exe"
else
    fail "threads.exe"
fi

if "$NTRUN" build/tests/memory.exe; then
    pass "memory.exe"
else
    fail "memory.exe"
fi

if "$NTRUN" --force-reloc build/tests/memory.exe; then
    pass "memory.exe (--force-reloc)"
else
    fail "memory.exe (--force-reloc)"
fi

set +e
"$NTRUN" build/tests/win32_raw.exe
rc=$?
set -e
if [[ "$rc" -eq 42 ]]; then
    pass "win32_raw.exe exited 42"
else
    fail "win32_raw.exe exited $rc (expected 42)"
fi

set +e
out="$("$NTRUN" build/tests/unimpl.exe 2>&1)"
rc=$?
set -e
echo "$out"
if [[ "$rc" -eq 127 && "$out" == *"GetDiskFreeSpaceA"* ]]; then
    pass "unimpl.exe exited 127 with missing API diagnostic"
else
    fail "unimpl.exe rc=$rc out='$out'"
fi

echo ""
echo "=== Running Benchmark Demo ==="
if "$NTRUN" build/demos/bench.exe; then
    pass "demos/bench.exe"
else
    fail "demos/bench.exe"
fi

rm -f /tmp/nt_hello.out /tmp/nt_hello_rel.out
echo ""
echo "=== Summary: $PASS passed, $FAIL failed ==="
[[ "$FAIL" -eq 0 ]]
