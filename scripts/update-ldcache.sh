#!/bin/sh

if [ "$(id -u)" = 0 ] && command -v ldconfig >/dev/null 2>&1; then
  exec ldconfig
fi
