#!/bin/bash
F="$1"
llvm-readobj --file-headers "$F" | grep -E "Machine|Subsystem|ImageBase|AddressOfEntryPoint" | head -6
llvm-readobj --coff-imports "$F" | grep -E "Name:|Symbol" | sed 's/^ *//' | tr '\n' ' ' | sed 's/Name: /\n/g'
echo
