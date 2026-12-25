#!/bin/bash

cleanup() {
    rm -f ./test.o ./test
}

trap cleanup EXIT

if [[ -z "$1" ]]; then
    for file in ./examples/*.lut; do
        name="${file##*/}"
        name="${name%.lut}"
        echo "$name"
    done
    exit
fi

target=""
dump=""
if [[ "$2" == "dev" ]]; then
    target="-c debug"
    dump="-a"
fi

RUN_ARGS="./examples/$1.lut -o test.o $dump"

yabs run $target -- $RUN_ARGS

echo "--------------------"
echo "linking"
echo "--------------------"

gcc test.o -o test -lraylib || exit

echo "--------------------"
echo "running"
echo "--------------------"

./test
echo "exited with: $?"
