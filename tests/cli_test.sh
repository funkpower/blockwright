#!/usr/bin/env bash
# CLI tests: cli_test.sh <blockwright-cli> <tests/data> <scratch dir>
set -uo pipefail
cli=$1 data=$2 tmp=$3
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

piece=$data/golden/tux.ans

expect "convert" 0 '^$' -- "$cli" convert "$piece" "$tmp/tux.ans"
if cmp -s "$piece" "$tmp/tux.ans"; then ok "convert output is byte-identical"; else bad "convert output differs"; fi

# an output inside the project directory it reads would become part of the
# project and nest in every later pack (#644)
"$cli" unpack "$piece" "$tmp/selfproj" > /dev/null
before=$(cd "$tmp/selfproj" && find . | LC_ALL=C sort)
expect "pack into the project directory is refused" 1 'self\.bwp: not written: it is inside the input project' -- "$cli" pack "$tmp/selfproj" "$tmp/selfproj/self.bwp"
expect "pack into a subfolder of the project is refused" 1 'not written: it is inside the input project' -- "$cli" pack "$tmp/selfproj" "$tmp/selfproj/extra/a.bwp"
expect "pack into the project by a ./ form is refused" 1 'not written: it is inside the input project' -- "$cli" pack "$tmp/selfproj" "$tmp/selfproj/../selfproj/./b.bwp"
expect "unpack into the project directory is refused" 1 'not written: it is inside the input project' -- "$cli" unpack "$tmp/selfproj" "$tmp/selfproj/sub"
after=$(cd "$tmp/selfproj" && find . | LC_ALL=C sort)
if [[ $before == "$after" ]]; then ok "the refused outputs left the project unchanged"; else bad "the project changed: $after"; fi
expect "pack to a sibling of the project still works" 0 '^$' -- "$cli" pack "$tmp/selfproj" "$tmp/selfproj-sibling.bwp"
expect "pack of a .bwp next to itself is unaffected" 0 '^$' -- "$cli" pack "$tmp/selfproj-sibling.bwp" "$tmp/selfproj-copy.bwp"

# sauce <file> <iCE 0|1>: append a SAUCE record (80 wide, 1 high) to a body under 256 bytes
sauce() {
  local size; size=$(($(wc -c < "$1")))
  {
    printf '\x1aSAUCE00%-35s%-20s%-20s20261021' '' '' ''
    printf "\\x$(printf %02x "$size")\\x00\\x00\\x00"
    printf '\x01\x01\x50\x00\x01\x00\x00\x00\x00\x00\x00'
    printf "\\x0$2"
    printf '%022d' 0 | tr 0 '\0'
  } >> "$1"
}
printf '\033[5;41mA\033[0;104mB' > "$tmp/lossy.ans"; sauce "$tmp/lossy.ans" 0
printf '\033[5;41mA' > "$tmp/blink.ans"; sauce "$tmp/blink.ans" 0
expect "lossy convert refused" 1 'warning: .*lossy\.ans: 1 blinking cell loses its blink' -- "$cli" convert "$tmp/lossy.ans" "$tmp/lossy-out.ans"
expect "lossy convert says why" 1 'lossy-out\.ans: not written: the conversion loses data \(--allow-lossy writes it anyway\)' -- "$cli" convert "$tmp/lossy.ans" "$tmp/lossy-out.ans"
if [[ -e $tmp/lossy-out.ans ]]; then bad "refused lossy convert left an output file"; else ok "refused lossy convert writes nothing"; fi
expect "--allow-lossy writes" 0 'warning: .*lossy\.ans: 1 blinking cell loses its blink' -- "$cli" convert --allow-lossy "$tmp/lossy.ans" "$tmp/lossy-out.ans"
expect "--allow-lossy output is iCE on" 0 '^flags: +0x1 \(iCE on' -- "$cli" info "$tmp/lossy-out.ans"

expect "unwritable output" 1 'no/such/dir/out\.ans' -- "$cli" convert "$piece" "$tmp/no/such/dir/out.ans"
# A write that fails partway (the file size limit stops it) leaves no partial
# output: no new file, an existing one untouched, and no temporary file.
# (Windows has no file size limit to set.)
fsz=$tmp/fsz && mkdir -p "$fsz"
if [[ -z ${BW_CLI_WINDOWS:-} ]]; then
  small() { (trap '' XFSZ; ulimit -f 1; "$@"); }  # 1 KiB limit; tux.ans is 2 KiB
  expect "short write fails" 1 'fsz/fresh\.ans: write failed: File too large' -- small "$cli" convert "$piece" "$fsz/fresh.ans"
  if [[ -e $fsz/fresh.ans ]]; then bad "short write left a partial file"; else ok "short write leaves no file"; fi
  printf 'old contents\n' > "$fsz/existing.ans"
  expect "short write over a file fails" 1 'existing\.ans' -- small "$cli" convert "$piece" "$fsz/existing.ans"
  if [[ $(<"$fsz/existing.ans") == "old contents" ]]; then ok "short write leaves the existing file"; else bad "short write changed the existing file"; fi
  cp "$piece" "$fsz/inplace.ans"
  expect "short in-place convert fails" 1 'inplace\.ans' -- small "$cli" convert "$fsz/inplace.ans" "$fsz/inplace.ans"
  if cmp -s "$piece" "$fsz/inplace.ans"; then ok "short in-place convert leaves the source"; else bad "short in-place convert damaged the source"; fi
  left=$(ls -A "$fsz" | grep -vxE 'existing\.ans|inplace\.ans')
  if [[ -z $left ]]; then ok "short writes leave no temporary file"; else bad "short writes left: $left"; fi
fi
cp "$piece" "$fsz/ok.ans"
expect "in-place convert" 0 '^$' -- "$cli" convert "$fsz/ok.ans" "$fsz/ok.ans"
if cmp -s "$piece" "$fsz/ok.ans"; then ok "in-place convert output is byte-identical"; else bad "in-place convert output differs"; fi

# UTF-8 .ans (#302): found by its bytes, read into the same cells, written as CP437
u8=$data/utf8/tux-utf8.ans
expect "convert a UTF-8 .ans" 0 '^$' -- "$cli" convert "$u8" "$tmp/from-u8.ans"
if cmp -s "$piece" "$tmp/from-u8.ans"; then ok "a UTF-8 .ans converts to the CP437 piece, byte for byte"; else bad "convert of the UTF-8 piece differs from the CP437 piece"; fi
expect "convert --output-encoding utf-8" 0 '^$' -- "$cli" convert --output-encoding utf-8 "$piece" "$tmp/to-u8.ans"
if cmp -s "$u8" "$tmp/to-u8.ans"; then ok "the CP437 piece written as UTF-8 is the UTF-8 piece, byte for byte"; else bad "convert --output-encoding utf-8 differs from tux-utf8.ans"; fi

# export --irc: the lines, and the budget
expect "export --irc" 0 '^17 lines, longest 79 bytes, 84 sent, budget 407: 0 over$' -- "$cli" export --irc "$piece" "$tmp/tux.txt"
if cmp -s "$data/golden-irc/tux.txt" "$tmp/tux.txt"; then ok "export --irc output is golden-irc's"; else bad "export --irc output differs from golden-irc/tux.txt"; fi
expect "over budget refused" 3 '^ +13 +79 +84  over by 24$' -- "$cli" export --irc --budget 60 "$piece" "$tmp/over.txt"
if [[ -e $tmp/over.txt ]]; then bad "refused export left an output file"; else ok "refused export writes nothing"; fi
# export never writes over its input, whatever name the output gives it
same=$tmp/same && mkdir -p "$same/sub"
cp "$piece" "$same/a.ans"
ln -s a.ans "$same/out-link.ans"   # the output is a symlink to the input
cp "$piece" "$same/real.ans"
ln -s real.ans "$same/in-link.ans" # the input is a symlink to the output
ln "$same/a.ans" "$same/hard.ans"  # a hard link to the input
expect "export onto the input refused" 1 'a\.ans: not written: it is the input file' -- "$cli" export --irc "$same/a.ans" "$same/a.ans"
expect "export onto ./input refused" 1 'not written: it is the input file' -- "$cli" export --irc "$same/a.ans" "$same/./a.ans"
expect "export onto a symlink to the input refused" 1 'out-link\.ans: not written: it is the input file' -- "$cli" export --irc "$same/a.ans" "$same/out-link.ans"
expect "export from a symlink onto its target refused" 1 'real\.ans: not written: it is the input file' -- "$cli" export --irc "$same/in-link.ans" "$same/real.ans"
expect "export onto a hard link to the input refused" 1 'hard\.ans: not written: it is the input file' -- "$cli" export --irc "$same/a.ans" "$same/hard.ans"
if cmp -s "$piece" "$same/a.ans" && cmp -s "$piece" "$same/real.ans"; then ok "refused export leaves the input"; else bad "refused export changed the input"; fi
if [[ -L $same/out-link.ans && -L $same/in-link.ans ]]; then ok "refused export leaves the symlinks"; else bad "refused export replaced a symlink"; fi
expect "render onto a symlink to the input refused" 1 'out-link\.ans: not written: it is the input file' -- "$cli" render "$same/a.ans" "$same/out-link.ans"
expect "export --micron onto the input refused" 1 'a\.ans: not written: it is the input file' -- "$cli" export --micron "$same/a.ans" "$same/a.ans"
if cmp -s "$piece" "$same/a.ans"; then ok "refused render and Micron export leave the input"; else bad "a refused render or Micron export changed the input"; fi
left=$(ls -A "$same" | grep -vxE 'a\.ans|out-link\.ans|real\.ans|in-link\.ans|hard\.ans|sub')
if [[ -z $left && -z $(ls -A "$same/sub") ]]; then ok "refused export leaves no stray file"; else bad "refused export left: $left $(ls -A "$same/sub")"; fi

# projects (PLAN §6): pack, unpack, snapshot, and every reader taking one
proj=$tmp/proj; mkdir -p "$proj"
expect "pack an .ans" 0 '^$' -- "$cli" pack "$piece" "$proj/tux.bwp"
expect "convert flattens a project" 0 '^$' -- "$cli" convert "$proj/tux.bwp" "$proj/flat.ans"
if cmp -s "$piece" "$proj/flat.ans"; then ok "an .ans through a project is byte-identical"; else bad "an .ans through a project differs"; fi
expect "unpack a zip" 0 '^$' -- "$cli" unpack "$proj/tux.bwp" "$proj/tux"
if [[ -f $proj/tux/manifest.json && -f $proj/tux/layers/1.json && -f $proj/tux/layers/1.cells ]]; then
  ok "unpack writes the layout"; else bad "unpack layout: $(cd "$proj/tux" && find . | sort | tr '\n' ' ')"; fi
expect "info: a project directory" 0 '^project: +directory$' -- "$cli" info "$proj/tux"
expect "pack a directory" 0 '^$' -- "$cli" pack "$proj/tux" "$proj/again.bwp"
if cmp -s "$proj/tux.bwp" "$proj/again.bwp"; then ok "zip, directory, zip is byte-identical"; else bad "zip, directory, zip differs"; fi
cp -r "$proj/tux" "$proj/tight"
sed 's/"bytes": 407/"bytes": 60/' "$proj/tight/manifest.json" > "$proj/tight/manifest.json.new" &&
  mv "$proj/tight/manifest.json.new" "$proj/tight/manifest.json"
expect "export takes the project's budget" 3 '^17 lines, longest 79 bytes, 84 sent, budget 60: 8 over$' -- "$cli" export --irc "$proj/tight" "$proj/tight.txt"
expect "snapshot a directory" 0 '^r1$' -- "$cli" snapshot "$proj/tux"
expect "snapshot again" 0 '^r2$' -- "$cli" snapshot "$proj/tux"
if cmp -s "$piece" "$proj/tux/snapshots/r2.ans"; then ok "a snapshot is the flattened .ans"; else bad "snapshot r2 differs from the piece"; fi
expect "snapshot a zip" 0 '^r1$' -- "$cli" snapshot "$proj/tux.bwp"
# a project whose last round is r999999999 has no rounds left: snapshot says
# so for the project, exit 1, and the project is left as it was (#380; it
# aborted on the core error)
"$cli" unpack "$piece" "$proj/full" >/dev/null 2>&1
mkdir -p "$proj/full/snapshots" && cp "$piece" "$proj/full/snapshots/r999999999.ans"
before=$(find "$proj/full" -type f -exec cksum {} + | sort)
out=$("$cli" snapshot "$proj/full" 2>&1); st=$?
if [[ $st -eq 1 && $out == "blockwright-cli: $proj/full: no rounds left after r999999999" ]]; then
  ok "snapshot with no rounds left: exit 1, one line naming the project"
else
  bad "snapshot with no rounds left: exit $st: $out"
fi
if [[ $(find "$proj/full" -type f -exec cksum {} + | sort) == "$before" ]]; then ok "snapshot with no rounds left writes nothing"; else bad "snapshot with no rounds left changed the project"; fi
cp "$proj/tux.bwp" "$proj/keep.bwp"
expect "a flat file never replaces a project" 1 'keep\.bwp: not written: convert writes \.ans, \.xb or \.bin; use pack for a project' -- "$cli" convert "$piece" "$proj/keep.bwp"
if cmp -s "$proj/tux.bwp" "$proj/keep.bwp"; then ok "the project is untouched"; else bad "convert wrote over a project"; fi
# by any name: a project zip named .ans, and a project directory
cp "$proj/tux.bwp" "$proj/keep.ans"
expect "a flat file never replaces a project named .ans" 1 'keep\.ans: not written: it is a project' -- "$cli" convert "$piece" "$proj/keep.ans"
if cmp -s "$proj/tux.bwp" "$proj/keep.ans"; then ok "the project named .ans is untouched"; else bad "convert wrote over a project named .ans"; fi
expect "a flat file never replaces a project directory" 1 'tux: not written: it is a project' -- "$cli" convert "$piece" "$proj/tux"
mkdir -p "$proj/photos"; echo precious > "$proj/photos/cat.jpg"
expect "unpack refuses a directory that isn't a project" 1 'photos: .*not empty and holds no project' -- "$cli" unpack "$piece" "$proj/photos"
if [[ $(ls "$proj/photos") == cat.jpg ]]; then ok "the directory is untouched"; else bad "unpack wrote into a non-project directory"; fi
expect "import-scene leaves an existing project" 1 'keep\.bwp: not written: it exists$' -- "$cli" import-scene "$tmp/scene.py" "$proj/keep.bwp"
expect "import-scene leaves a folder that holds something" 1 "photos: not written: it exists and isn't an empty directory" -- "$cli" import-scene "$tmp/scene.py" "$proj/photos"
if [[ $(ls "$proj/photos") == cat.jpg ]] && cmp -s "$proj/tux.bwp" "$proj/keep.bwp"; then ok "import-scene changed neither"; else bad "import-scene wrote over something"; fi
printf 'PK\x03\x04 not really' > "$proj/broken.bwp"
expect "a damaged project is an error, not an .ans" 1 'broken\.bwp: .*not a project zip' -- "$cli" info "$proj/broken.bwp"
# an .ans opens as the editor opens it: bright backgrounds turn iCE on, and blink is lost then
expect "pack: blink lost on opening" 0 'warning: .*lossy\.ans: 1 blinking cell loses its blink' -- "$cli" pack "$tmp/lossy.ans" "$proj/lossy.bwp"
"$cli" convert --allow-lossy "$tmp/lossy.ans" "$proj/lossy-direct.ans" 2> /dev/null
"$cli" convert "$proj/lossy.bwp" "$proj/lossy-via.ans"
if cmp -s "$proj/lossy-direct.ans" "$proj/lossy-via.ans"; then ok "a project writes the .ans convert writes"; else bad "pack then convert differs from convert"; fi
"$cli" unpack "$piece" "$proj/linked" > /dev/null
echo precious > "$proj/victim"
ln -s ../victim "$proj/linked/.manifest.json.bw-tmp"
# a hidden entry isn't the project's, whatever it is: skipped, never written through
expect "snapshot skips a hidden link in a project" 0 '^r1$' -- "$cli" snapshot "$proj/linked"
if [[ $(cat "$proj/victim") == precious && -L $proj/linked/.manifest.json.bw-tmp && -f $proj/linked/snapshots/r1.ans ]]; then ok "the link's target is untouched"; else bad "snapshot wrote through a link"; fi

# a colour an .ans can't hold is a loss
rgb=$tmp/rgb
cp -R "$data/irc-target/rgb" "$rgb"
expect "convert refuses a colour it can't hold" 1 'warning: .*rgb: 1 cell is in a colour the file can.t hold, written as the nearest of the 16' -- "$cli" convert "$rgb" "$tmp/rgb.ans"
if [[ -e $tmp/rgb.ans ]]; then bad "refused RGB convert wrote a file"; else ok "refused RGB convert writes nothing"; fi
expect "convert --allow-lossy writes the nearest" 0 'nearest of the 16' -- "$cli" convert --allow-lossy "$rgb" "$tmp/rgb.ans"

# the user's library: nothing goes without --yes, and nothing outside it goes
export BLOCKWRIGHT_USER_LIBRARY=$tmp/lib
"$cli" library new "My Trees" > /dev/null
expect "library add" 0 'small-star\.ans$' -- "$cli" library add "My Trees" "$data/library/sky"
star=$tmp/lib/my-trees/small-star.ans
expect "library remove without --yes refuses" 1 'run again with --yes' -- "$cli" library remove "$star"
expect "library delete without --yes refuses" 1 "would remove .*my-trees" -- "$cli" library delete "My Trees"
if [[ -f $star && -f ${star%.ans}.json ]]; then ok "both keep the stamp"; else bad "a stamp went without --yes"; fi
cp "$piece" "$tmp/mine.ans"
expect "library remove refuses a file outside the library" 1 "isn't in the library" -- "$cli" library remove --yes "$tmp/mine.ans"
if cmp -s "$piece" "$tmp/mine.ans"; then ok "the file outside is untouched"; else bad "library remove touched a file outside the library"; fi

echo "$fails failure(s)"
[[ $fails -eq 0 ]]
