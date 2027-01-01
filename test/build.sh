#!/bin/sh
# Builds the rules and the game for this computer, for test_rules.py (Mac and Linux; on Windows use build.bat)
cd "$(dirname "$0")" || exit 1
c="${CXX:-c++} -O2 -std=c++17 -Wall"
$c rules_main.cpp ../firmware/src/rules.cpp -o rules &&
$c -Istubs game_main.cpp ../firmware/src/game.cpp ../firmware/src/rules.cpp -o game
