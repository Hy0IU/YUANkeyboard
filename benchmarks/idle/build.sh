#!/bin/sh
set -eu
d=${1:?supply a temporary build directory}
clang -Os -DHEADLESS listener.c -o "$d/bg-c"
clang -Os -c listener.c -o "$d/listener.o"
clang -Os -fobjc-arc menu.m "$d/listener.o" -framework AppKit -o "$d/menu-objc"
swiftc -Osize -import-objc-header listener.h background.swift "$d/listener.o" -o "$d/bg-swift"
swiftc -Osize -import-objc-header listener.h menu.swift "$d/listener.o" -o "$d/menu-swift"
swiftc -Osize -import-objc-header listener.h -parse-as-library extra.swift "$d/listener.o" -o "$d/menu-swiftui"
