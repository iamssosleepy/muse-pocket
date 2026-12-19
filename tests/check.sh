#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
javac -encoding UTF-8 -d "$d" mobile/PhoneRelay.java mobile/TerminalPolicy.java mobile/TerminalHealth.java tests/TerminalTest.java tests/RelayMetricsTest.java
java -cp "$d" tw.eric.musepocket.TerminalTest
java -cp "$d" tw.eric.musepocket.RelayMetricsTest
python3 tests/test_cards.py
python3 tests/test_idle_wake.py
python3 tests/test_health.py
python3 tests/test_motion.py
