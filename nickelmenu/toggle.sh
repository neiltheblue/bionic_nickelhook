#!/bin/sh
DIR="/mnt/onboard/.adds/bionickobo"
mkdir -p "$DIR/backups"

if [ "$1" = "status" ]; then
    if [ -f "$DIR/disabled" ]; then
        echo "Bionic Reading: OFF"
    else
        echo "Bionic Reading: ON"
    fi
    exit 0
fi

if [ -f "$DIR/disabled" ]; then
    rm -f "$DIR/disabled"
    echo "Bionic Reading: ON"
else
    touch "$DIR/disabled"
    count=0
    for b in "$DIR/backups"/*.orig.epub; do
        [ -f "$b" ] || continue
        [ -f "$b.path" ] || continue
        dest=$(cat "$b.path")
        if [ -n "$dest" ]; then
            cp -f "$b" "$dest" && count=$((count + 1))
        fi
    done
    echo "Bionic Reading: OFF (restored $count)"
fi
