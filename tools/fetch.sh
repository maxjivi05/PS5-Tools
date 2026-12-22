#!/usr/bin/env bash
set -euo pipefail

url="${1:?usage: fetch.sh <url> <sha256> <file>}"
sum="${2:?usage: fetch.sh <url> <sha256> <file>}"
file="${3:?usage: fetch.sh <url> <sha256> <file>}"

good() { echo "$sum  $1" | sha256sum --check --status 2> /dev/null; }

good "$file" && exit 0
mkdir -p "$(dirname "$file")"
curl --fail --location --silent --show-error --retry 3 --output "$file.part" "$url"
good "$file.part" || {
  rm -f "$file.part"
  echo "$url does not match its SHA-256" >&2
  exit 1
}
mv "$file.part" "$file"
