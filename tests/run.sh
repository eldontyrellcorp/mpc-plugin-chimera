#!/bin/sh
# Tests of the native build (run the SDK's tools/build.py first; SDK is the MPC Plugin SDK checkout).
#   preset_render: every program (8-note chord + mod wheel + aftertouch: level, NaN, CPU, WAVs),
#                  then a feature sweep: every mutant, FX type, delay/reverb type, arp mode, HQ,
#                  envelope delay/hold/curve, vowel filter (finite, audible, no clip, changes the sound)
#   host_sim:      the SDK's MPC host simulator
set -e
cd "$(dirname "$0")/.."
SDK=${SDK:-../mpc-plugin-builder-sdk}
mkdir -p build/tests
g++ -std=c++17 -O2 -Wall -I"$SDK/framework" tests/preset_render.cpp -ldl -o build/tests/preset_render
./build/tests/preset_render build/native/chimera.so build/tests
"$SDK/.sdk-tools/host_sim" build/native/chimera.so test --seconds 3 --notes 48,55,60,64,67,72,76,79 --wav build/test.wav | tail -1
