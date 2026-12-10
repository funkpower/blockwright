#!/usr/bin/env bash
# packaging/windows/check-msi on stand-in MSIs: check_msi_test.sh <check-msi> <scratch dir>
# wixl makes a small MSI with every file check-msi asks for (empty
# stand-ins), and check-msi --no-wine reads its tables: it passes, and it
# fails on a wrong version, a wrong product name, a missing file and a
# missing help bundle. Its summary line is checked again with a wc that pads
# its count as BSD's does, and its wine steps run against a stand-in wine
# that installs empty programs reporting a version: a program that reports
# 1.2.34 fails a check for 1.2.3. Skipped without msitools (wixl and msiinfo).
set -uo pipefail
check=$1 tmp=$2
for t in wixl msiinfo; do
  command -v "$t" >/dev/null || { echo "skip: no $t (msitools)"; exit 77; }
done
rm -rf "$tmp" && mkdir -p "$tmp"
fail=0
bad() { echo "FAIL: $*"; fail=1; }

# make <msi> <product name> <version> <file>... : files under INSTALLDIR\bin
make() {
  local msi=$1 name=$2 version=$3 i=0 f
  shift 3
  mkdir -p "$tmp/files"
  {
    echo '<?xml version="1.0" encoding="utf-8"?>'
    echo '<Wix xmlns="http://schemas.microsoft.com/wix/2006/wi">'
    echo "  <Product Id=\"*\" Name=\"$name\" Language=\"1033\" Version=\"$version\" Manufacturer=\"test\""
    echo '           UpgradeCode="11111111-2222-3333-4444-555555555555">'
    echo '    <Package InstallerVersion="500" Compressed="yes" InstallScope="perMachine"/>'
    echo '    <Media Id="1" Cabinet="t.cab" EmbedCab="yes"/>'
    echo '    <Directory Id="TARGETDIR" Name="SourceDir"><Directory Id="ProgramFiles64Folder">'
    echo '      <Directory Id="INSTALLDIR" Name="Blockwright"><Directory Id="BIN" Name="bin">'
    for f in "$@"; do
      i=$((i + 1))
      : >"$tmp/files/$f"
      printf '        <Component Id="C%d" Guid="11111111-2222-3333-4444-%012d" Win64="yes">' "$i" "$i"
      echo "<File Id=\"F$i\" Name=\"$f\" Source=\"$tmp/files/$f\" KeyPath=\"yes\"/></Component>"
    done
    echo '      </Directory></Directory>'
    echo '    </Directory></Directory>'
    echo '    <Feature Id="Main" Level="1">'
    for ((i = 1; i <= $#; i++)); do echo "      <ComponentRef Id=\"C$i\"/>"; done
    echo '    </Feature>'
    echo '  </Product>'
    echo '</Wix>'
  } >"$tmp/t.wxs"
  wixl -a x64 -o "$msi" "$tmp/t.wxs" || { echo "wixl failed"; exit 1; }
}

all=(blockwright.exe blockwright-cli.exe Qt6Core.dll Qt6Gui.dll Qt6Widgets.dll Qt6Svg.dll
     qwindows.dll qpdf.dll qsvg.dll bundle.json)
make "$tmp/blockwright-1.2.3-x86_64.msi" Blockwright 1.2.3 "${all[@]}"
make "$tmp/nohelp.msi" Blockwright 1.2.3 "${all[@]:0:9}"
make "$tmp/noqpdf.msi" Blockwright 1.2.3 "${all[@]:0:7}" qsvg.dll bundle.json
make "$tmp/other.msi" Blockwrite 1.2.3 "${all[@]}"

out=$("$check" --no-wine --with-help "$tmp/blockwright-1.2.3-x86_64.msi" 2>&1) \
  || bad "a whole MSI, its version from its name: $out"
grep -qx "check-msi: blockwright-1.2.3-x86_64.msi: Blockwright 1.2.3, 10 files" <<<"$out" \
  || bad "the summary line: $out"
"$check" --no-wine --version 1.2.3 "$tmp/nohelp.msi" >/dev/null 2>&1 \
  || bad "no help bundle and no --with-help"

expect() {  # expect <message> <check-msi args>...
  local want=$1 out
  shift
  if out=$("$check" --no-wine "$@" 2>&1); then
    bad "check-msi $* passed"
  elif ! grep -qF "$want" <<<"$out"; then
    bad "check-msi $*: '$out', not '$want'"
  fi
}
expect "ProductVersion is '1.2.3', not 1.2.4" --version 1.2.4 "$tmp/blockwright-1.2.3-x86_64.msi"
expect "ProductName is 'Blockwrite', not Blockwright" --version 1.2.3 "$tmp/other.msi"
expect "the MSI holds no qpdf.dll" --version 1.2.3 "$tmp/noqpdf.msi"
expect "the MSI holds no bundle.json" --version 1.2.3 --with-help "$tmp/nohelp.msi"
expect "no version in its name; pass --version" "$tmp/nohelp.msi"
expect "no such file" "$tmp/none.msi"

# A wc that pads its count as BSD's does (FreeBSD, macOS): the count in the
# summary line must not depend on it.
mkdir -p "$tmp/bsdwc"
real_wc=$(command -v wc)
printf '#!/bin/sh\nprintf "%%8d\\n" $("%s" "$@")\n' "$real_wc" >"$tmp/bsdwc/wc"
chmod +x "$tmp/bsdwc/wc"
[[ $(PATH=$tmp/bsdwc:$PATH wc -l <<<$'a\nb') == "       2" ]] || bad "the padding wc doesn't pad"
out=$(PATH=$tmp/bsdwc:$PATH "$check" --no-wine --with-help "$tmp/blockwright-1.2.3-x86_64.msi" 2>&1) \
  || bad "a whole MSI, with a padding wc: $out"
grep -qx "check-msi: blockwright-1.2.3-x86_64.msi: Blockwright 1.2.3, 10 files" <<<"$out" \
  || bad "the summary line, with a padding wc: $out"

# A stand-in wine: msiexec /i puts empty programs in Program Files, each
# answers --version with "<name> $FAKE_VERSION (0000000)", msiexec /x
# removes them. Without --qt the main-window step is skipped.
mkdir -p "$tmp/wine"
cat >"$tmp/wine/wine" <<'WINE'
#!/usr/bin/env bash
dir="$WINEPREFIX/drive_c/Program Files/Blockwright"
case $1 in
  wineboot) exit 0 ;;
  msiexec)
    case $2 in
      /i) mkdir -p "$dir/bin/platforms" && : >"$dir/bin/blockwright.exe" && : >"$dir/bin/blockwright-cli.exe" ;;
      /x) rm -rf "$dir" ;;
    esac ;;
  *.exe) n=$(basename "$1" .exe); printf '%s %s (0000000)\r\n' "$n" "$FAKE_VERSION" ;;
esac
WINE
printf '#!/bin/sh\nexit 0\n' >"$tmp/wine/wineserver"
chmod +x "$tmp/wine/wine" "$tmp/wine/wineserver"
wine_check() { FAKE_VERSION=$1 QT_WIN= PATH=$tmp/wine:$PATH TMPDIR=$tmp "$check" --version 1.2.3 "$tmp/nohelp.msi" 2>&1; }
out=$(wine_check 1.2.3) || bad "the stand-in wine, the right version: $out"
grep -qx "check-msi: installed blockwright.exe: blockwright 1.2.3 (0000000)" <<<"$out" \
  || bad "the installed version line: $out"
for v in 1.2.34 1.2.3.1 11.2.3; do
  if out=$(wine_check "$v"); then
    bad "a program that says $v passed a check for 1.2.3"
  elif ! grep -qF "blockwright-cli.exe --version says 'blockwright-cli $v (0000000)', not 1.2.3" <<<"$out"; then
    bad "a program that says $v: '$out'"
  fi
done

rm -rf "$tmp"
((fail == 0)) && echo "check_msi: ok"
exit "$fail"
