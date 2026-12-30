'use strict';
// Extra compiler flags for every C++ host test: AddressSanitizer and UndefinedBehaviorSanitizer by default, so a read
// or write past a buffer, a use after free or undefined behaviour stops the test at once with file, line and stack
// instead of passing by luck (memory past a buffer often holds nothing that matters - until it does on the device).
// UWN_NO_SANITIZE=1 leaves them out (a compiler without the sanitizer runtime); HOST_CXXFLAGS adds more flags.
const SANITIZE = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-sanitize-recover=undefined'];

function hostCxxFlags() {
  return [...(process.env.UWN_NO_SANITIZE ? [] : SANITIZE),
    ...(process.env.HOST_CXXFLAGS ? process.env.HOST_CXXFLAGS.split(/\s+/).filter(Boolean) : [])];
}

module.exports = {hostCxxFlags};
