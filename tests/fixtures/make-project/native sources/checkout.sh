#!/bin/sh
set -eu
test "$#" = 1
test "$1" = 'one argument $literal ; still one'
test -f receipt.txt
exec ./app
