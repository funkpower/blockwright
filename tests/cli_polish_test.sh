#!/usr/bin/env bash
# CLI polish tests: cli_polish_test.sh <blockwright-cli> <tests/data> <scratch dir>
# Output extensions, strict numbers, usage after an unknown option, the
# library's refusals, a clamped SAUCE height and an empty IRC file.
set -uo pipefail
cli=$1 data=$2 tmp=$3
chmod -R u+rwx "$tmp" 2>/dev/null
rm -rf "$tmp" && mkdir -p "$tmp/home" "$tmp/lib"
export HOME=$tmp/home XDG_DATA_HOME=$tmp/home BLOCKWRIGHT_USER_LIBRARY=$tmp/lib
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
# refuse <name> <exit status> <pattern that must be absent> -- command...
absent() {
  local name=$1 want=$2 pat=$3; shift 4
  local out st
  out=$("$@" 2>&1); st=$?
  if [[ $st -ne $want ]]; then bad "$name: exit $st, wanted $want: $out"; return; fi
  if grep -Eq -- "$pat" <<<"$out"; then bad "$name: output matches /$pat/: $out"; return; fi
  ok "$name"
}

art=$data/golden/battlestation.ans

# a. an output named for another format
expect "render refuses an .ans output" 2 'render writes a PNG .*\.png.*\.ans names ANSI' -- "$cli" render "$art" "$tmp/out.ans"
expect "render refuses an .irc output" 2 'names IRC text' -- "$cli" render "$art" "$tmp/out.irc"
expect "convert refuses a .png output" 2 'convert writes ANSI, XBIN or BIN .*\.png names PNG' -- "$cli" convert "$art" "$tmp/out.png"
expect "convert refuses an .mu output" 2 'names Micron' -- "$cli" convert "$art" "$tmp/out.mu"
expect "render takes .PNG" 0 '' -- "$cli" render "$art" "$tmp/out.PNG"
expect "render takes an unknown extension" 0 '' -- "$cli" render "$art" "$tmp/out.img"
expect "render takes no extension" 0 '' -- "$cli" render "$art" "$tmp/outplain"
expect "convert takes .xb" 0 '' -- "$cli" convert "$art" "$tmp/out.xb"
expect "convert takes an unknown extension" 0 '' -- "$cli" convert "$art" "$tmp/out.dat"
[[ ! -e $tmp/out.ans ]] && ok "the refused output was not written" || bad "out.ans was written"

# b. the .json taken as a sidecar
mkdir "$tmp/in"
cp "$art" "$tmp/in/one.ans"
echo '{"unrelated": 1}' >"$tmp/in/one.json"
"$cli" library new c >/dev/null 2>&1
expect "library add names the .json it read" 1 'one\.json' -- "$cli" library add c "$tmp/in/one.ans"

# c. strict numbers
for v in +2 ' 2' '2 '; do
  expect "render --scale '$v' refused" 2 '--scale must be' -- "$cli" render --scale "$v" "$art" "$tmp/s.png"
done
expect "render --scale 02 accepted" 0 '' -- "$cli" render --scale 02 "$art" "$tmp/s.png"
expect "render --scale with 18 leading zeros accepted" 0 '' -- "$cli" render --scale 0000000000000000002 "$art" "$tmp/s.png"
expect "render --scale -2 refused" 2 '--scale must be' -- "$cli" render --scale=-2 "$art" "$tmp/s.png"
expect "shade --steps +2 refused" 2 '--steps must be' -- "$cli" shade --ramp fire --steps +2 "$art" "$tmp/x.ans"
expect "export --irc --budget +400 refused" 2 '--budget takes' -- "$cli" export --irc --budget +400 "$art" "$tmp/x.irc"
expect "export --irc --budget ' 400' refused" 2 '--budget takes' -- "$cli" export --irc --budget ' 400' "$art" "$tmp/x.irc"
expect "lint --box with a space refused" 2 '--box takes' -- "$cli" lint --box '0, 0,5,5' "$art"
expect "lint --box with a plus refused" 2 '--box takes' -- "$cli" lint --box '+0,0,5,5' "$art"
expect "run-generators --layer +1 refused" 2 '--layer takes' -- "$cli" run-generators --layer +1 "$data/projects/none.bwp"

# d. an unknown global option prints the usage
expect "an unknown global option prints the usage" 2 '^usage: blockwright-cli info' -- "$cli" --bogus
expect "an unknown option after a command prints the usage" 2 'usage: blockwright-cli info' -- "$cli" render --bogus "$art" "$tmp/s.png"

# e. a SAUCE height past 5000
pad() { printf "%-$1s" ""; }
zeros() { head -c "$1" /dev/zero; }
{
  printf 'hi\032SAUCE00'
  pad 35; pad 20; pad 20; printf '20260101'
  zeros 4; printf '\001\001\120\000\160\027'
  zeros 4; zeros 2; zeros 22
} >"$tmp/tall.ans"
expect "a clamped SAUCE height warns" 0 'warning: .*tall\.ans: its SAUCE height is 6000 rows; the canvas is cut to 5000' -- "$cli" info "$tmp/tall.ans"
absent "a SAUCE height within 5000 does not warn" 0 'SAUCE height' -- "$cli" info "$art"

# f. library list --dir <missing>
want=$("$cli" library list "$tmp/missing" 2>&1); wst=$?
got=$("$cli" library list --dir "$tmp/missing" 2>&1); gst=$?
if [[ $wst -eq 1 && $gst -eq 1 && $got == "$want" ]]; then ok "library list --dir <missing> matches the positional"
else bad "library list --dir <missing>: exit $gst '$got', the positional gives $wst '$want'"; fi

# g. library remove with bad arguments
absent "library remove of a non-stamp isn't 'run again'" 2 'run again with --yes' -- "$cli" library remove "$tmp/in/one.json"
expect "library remove of a non-stamp is a usage error" 2 'usage: blockwright-cli' -- "$cli" library remove "$tmp/in/one.json"
expect "library remove --yes of a non-stamp is a usage error" 2 'usage: blockwright-cli' -- "$cli" library remove --yes "$tmp/in/one.json"
: >"$tmp/y.txt"
expect "library remove --yes of a .txt is a usage error" 2 "isn't one" -- "$cli" library remove --yes "$tmp/y.txt"

# h. an empty IRC file is a blank document
: >"$tmp/empty.irc"
: >"$tmp/empty.txt"
expect "info reads an empty .irc" 0 'size:' -- "$cli" info "$tmp/empty.irc"
expect "info reads an empty .txt" 0 'size:' -- "$cli" info "$tmp/empty.txt"
expect "convert --from irc reads an empty .txt" 0 '' -- "$cli" convert --from irc "$tmp/empty.txt" "$tmp/empty.ans"
: >"$tmp/empty.ans2"
expect "info still refuses an empty .ans" 1 'empty file' -- "$cli" info "$tmp/empty.ans2"

[[ $fails -eq 0 ]] || { echo "$fails failed"; exit 1; }
