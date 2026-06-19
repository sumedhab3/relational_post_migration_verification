#!/usr/bin/env bash

grep '"name"' config.json | sed 's/.*"name":[[:space:]]*"\([^"]*\)".*/\1/' | while read -r name; do
    ./bench -m aggregate -d $name -s
    ./bench -m checksum -d $name
    ./bench -m iblt -d $name
    ./bench -m rbsr -d $name
    ./bench -m bloom -d $name
    ./bench -m riblt -d $name
    ./bench -m xor -d $name
    ./bench -m rlh -d $name
    ./bench -m certainsync -d $name
    ./bench -m merkle -d $name
    ./bench -m mbt -d $name
    ./bench -m hashtable -d $name
    # ./bench -m pbs -d $name
    # ./bench -m pinsketch -d $name
    # ./bench -m psr -d $name
done
