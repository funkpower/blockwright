#!/usr/bin/env bash
# CLI smart prefab tests: cli_prefab_test.sh <blockwright-cli> <tests/data> <scratch dir>
# prefab --list, --spec and drawing, and a project's prefab layer added and
# run with no blockwright-cli on PATH: the CLI runs itself.
set -uo pipefail
cli=$1 data=$2 tmp=$3
if [[ -n ${BW_CLI_WINDOWS:-} ]]; then
  echo "skip: PATH=/usr/bin:/bin is a POSIX one (test_prefab.cpp covers the drawing everywhere)"
  exit 77
fi
rm -rf "$tmp" && mkdir -p "$tmp"
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }

# expect <name> <exit status> <stdout+stderr pattern> -- command...
expect() {
  local name=$1 want=$2 pat=$3; shift 4
  local out st
  out=$("$@" 2>&1); st=$?
  if [[ $st -ne $want ]]; then bad "$name: exit $st, wanted $want: $out"; return; fi
  if ! grep -Eq -- "$pat" <<<"$out"; then bad "$name: output doesn't match /$pat/: $out"; return; fi
  ok "$name"
}

layer='"layer": {"id": 2, "name": "p", "x": 0, "y": 0, "width": 80, "height": 25}'
in80='{"canvas": {"width": 80, "height": 25, "ice": true}, '"$layer"', "params": {}}'

expect "--help lists prefab" 0 'prefab <kind>' -- "$cli" --help
expect "prefab --list names sky" 0 '^sky$' -- "$cli" prefab --list
expect "prefab --list names stars" 0 '^stars$' -- "$cli" prefab --list
for k in sun-moon mountains tree-line ground water smoke fire figures; do
  expect "prefab --list names $k" 0 "^$k\$" -- "$cli" prefab --list
  expect "prefab $k --spec is its generator.json" 0 "\"command\": \\[\"blockwright-cli\", \"prefab\", \"$k\"\\]" -- "$cli" prefab "$k" --spec
done
expect "prefab sky --spec is its generator.json" 0 '"command": \["blockwright-cli", "prefab", "sky"\]' -- "$cli" prefab sky --spec
kindsAre='the kinds are sky, stars, sun-moon, mountains, tree-line, ground, water, smoke, fire or figures'
expect "an unknown kind names the kinds" 1 "no prefab \"comet\": $kindsAre" -- "$cli" prefab comet
expect "an unknown kind's --spec names the kinds" 1 "$kindsAre" -- "$cli" prefab comet --spec
expect "prefab without a kind" 2 'prefab takes a kind' -- "$cli" prefab
expect "prefab with two kinds" 2 'prefab takes a kind' -- "$cli" prefab sky stars
expect "--list takes nothing else" 2 'prefab --list takes nothing else' -- "$cli" prefab --list sky
expect "--spec belongs to prefab" 2 'not an info option' -- "$cli" info --spec "$data/golden/tux.ans"
expect "a bad time is refused" 1 '"time" is "noon", not dawn, day, dusk or night' \
  -- sh -c 'printf %s "$1" | "$2" prefab sky' sh '{"canvas": {"width": 8, "height": 4}, "params": {"time": "noon"}}' "$cli"
expect "a bad body is refused" 1 '"body" is "star", not sun or moon' \
  -- sh -c 'printf %s "$1" | "$2" prefab sun-moon' sh '{"canvas": {"width": 8, "height": 4}, "params": {"body": "star"}}' "$cli"
expect "a bad depth is refused" 1 '"depth" is "close", not far, mid or near' \
  -- sh -c 'printf %s "$1" | "$2" prefab tree-line' sh '{"canvas": {"width": 8, "height": 4}, "params": {"depth": "close"}}' "$cli"
expect "a height out of range is refused" 1 'parameter "height"' \
  -- sh -c 'printf %s "$1" | "$2" prefab mountains' sh '{"canvas": {"width": 8, "height": 4}, "params": {"height": 0}}' "$cli"
expect "bad JSON is refused" 1 'not a JSON object' -- sh -c 'printf "{" | "$1" prefab stars' sh "$cli"

# the bytes are the fixed ones test_prefab.cpp checks
printf '%s' "$in80" | "$cli" prefab sky > "$tmp/sky.ans" || bad "prefab sky"
if cmp -s "$tmp/sky.ans" "$data/prefab/sky-80x25.ans"; then ok "prefab sky writes the fixed bytes"; else bad "prefab sky's bytes differ"; fi
in80s='{"canvas": {"width": 80, "height": 25, "ice": true}, '"$layer"', "params": {"seed": 42, "density": 40}}'
printf '%s' "$in80s" | "$cli" prefab stars > "$tmp/stars.ans" || bad "prefab stars"
if cmp -s "$tmp/stars.ans" "$data/prefab/stars-80x25.ans"; then ok "prefab stars writes the fixed bytes"; else bad "prefab stars's bytes differ"; fi
for k in sun-moon mountains tree-line ground water smoke fire figures; do
  printf '%s' "$in80" | "$cli" prefab "$k" > "$tmp/$k.ans" || bad "prefab $k"
  if cmp -s "$tmp/$k.ans" "$data/prefab/$k-80x25.ans"; then ok "prefab $k writes the fixed bytes"; else bad "prefab $k's bytes differ"; fi
done
expect "the output is the layer's size" 0 '^size: +80x25' -- "$cli" info "$tmp/sky.ans"

# a project's prefab layers, with no blockwright-cli on PATH
"$cli" pack "$data/golden/tux.ans" "$tmp/p.bwp" >/dev/null || bad "pack"
mkdir -p "$tmp/sky" "$tmp/stars"
"$cli" prefab sky --spec > "$tmp/sky/generator.json" || bad "sky --spec"
"$cli" prefab stars --spec > "$tmp/stars/generator.json" || bad "stars --spec"
expect "add-generator adds a sky with no CLI on PATH" 0 '^layer 2 \(sky\): 30x17$' \
  -- env PATH=/usr/bin:/bin "$cli" add-generator "$tmp/p.bwp" "$tmp/sky"
expect "add-generator adds stars with no CLI on PATH" 0 '^layer 3 \(stars\): 30x17$' \
  -- env PATH=/usr/bin:/bin "$cli" add-generator "$tmp/p.bwp" "$tmp/stars"
# three figures at scale 2 are too wide for the 30-column layer, and say so
mkdir -p "$tmp/figures-wide"
"$cli" prefab figures --spec > "$tmp/figures-wide/generator.json" || bad "figures --spec"
expect "add-generator refuses figures that don't fit, saying why" 1 '3 figures at scale 2 need 45 columns; the layer has 30' \
  -- env PATH=/usr/bin:/bin "$cli" add-generator "$tmp/p.bwp" "$tmp/figures-wide"
n=3
for k in sun-moon mountains tree-line ground water smoke fire figures; do
  n=$((n + 1))
  mkdir -p "$tmp/$k"
  "$cli" prefab "$k" --spec > "$tmp/$k/generator.json" || bad "$k --spec"
  if [ "$k" = figures ]; then  # at scale 1 they fit
    sed 's/"label": "Scale", "min": 1, "max": 8, "default": 2/"label": "Scale", "min": 1, "max": 8, "default": 1/' \
      "$tmp/$k/generator.json" > "$tmp/$k/g" && mv "$tmp/$k/g" "$tmp/$k/generator.json"
  fi
  expect "add-generator adds $k with no CLI on PATH" 0 "^layer $n \\($k\\): 30x17\$" \
    -- env PATH=/usr/bin:/bin "$cli" add-generator "$tmp/p.bwp" "$tmp/$k"
done
expect "run-generators runs all ten with no CLI on PATH" 0 '^10 generators run$' \
  -- env PATH=/usr/bin:/bin "$cli" run-generators "$tmp/p.bwp"
expect "info lists the sky layer at the output's size" 0 '^  2  generator  30x17 at 0,0 .* sky$' -- "$cli" info "$tmp/p.bwp"
expect "info lists the stars layer at the output's size" 0 '^  3  generator  30x17 at 0,0 .* stars$' -- "$cli" info "$tmp/p.bwp"
expect "info lists the water layer at the output's size" 0 '^  8  generator  30x17 at 0,0 .* water$' -- "$cli" info "$tmp/p.bwp"
expect "info lists the figures layer at the output's size" 0 '^  11  generator  30x17 at 0,0 .* figures$' -- "$cli" info "$tmp/p.bwp"

# a blockwright-cli on PATH is never the one a prefab layer runs
mkdir -p "$tmp/bin"
printf '#!/bin/sh\necho decoy >&2\nexit 9\n' > "$tmp/bin/blockwright-cli"
chmod +x "$tmp/bin/blockwright-cli"
expect "a decoy on PATH isn't run" 0 '^10 generators run$' \
  -- env PATH="$tmp/bin:/usr/bin:/bin" "$cli" run-generators "$tmp/p.bwp"
# but a command with another argument is any other program's, found on PATH
mkdir -p "$tmp/extra"
sed 's/"prefab", "sky"\]/"prefab", "sky", "--x"]/' "$tmp/sky/generator.json" > "$tmp/extra/generator.json"
expect "an extra argument runs what PATH finds" 1 'decoy' \
  -- env PATH="$tmp/bin:/usr/bin:/bin" "$cli" add-generator "$tmp/p.bwp" "$tmp/extra"

echo "$fails failure(s)"
[[ $fails -eq 0 ]]
