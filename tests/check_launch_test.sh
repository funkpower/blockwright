#!/bin/sh
# scripts/check-launch without a container: check_launch_test.sh <repo> <scratch dir>
# Its usage errors exit 2 and a missing engine 3; with a fake engine in
# place of docker, what it hands the container (the artifact, itself and
# tux.ans under /check, the kind, version and commit; the sandbox options
# for a Flatpak only) and how it reads the container's exit (0 PASS, 1 FAIL,
# anything else ERROR and 3), one line on stdout. POSIX sh and tools only.
repo=$1
tmp=$2
script=$repo/scripts/check-launch
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }

rm -rf "$tmp"
mkdir -p "$tmp/bin" || exit 1
tmp=$(cd "$tmp" && pwd)
: >"$tmp/blockwright-1.2.3-x86_64.AppImage"
: >"$tmp/blockwright-1.2.3-x86_64.flatpak"
: >"$tmp/oddname.AppImage"
app=$tmp/blockwright-1.2.3-x86_64.AppImage

# <label> <want status> <want stderr substring> <args...>
status_is() {
  label=$1 want=$2 msg=$3
  shift 3
  out=$(sh "$script" "$@" 2>&1 >/dev/null)
  st=$?
  case $out in
    *"$msg"*) [ "$st" -eq "$want" ] && { ok "$label"; return; } ;;
  esac
  bad "$label (exit $st, want $want): $out"
}

out=$(sh "$script" --help 2>&1); st=$?
case $out in
  *"<appimage|flatpak> ARTIFACT"*"Exit status"*) [ "$st" -eq 0 ] && ok "--help exits 0 with the usage" || bad "--help exits $st" ;;
  *) bad "--help: $out" ;;
esac
status_is "an unknown option" 2 "unknown option --frobnicate" --frobnicate appimage "$app"
status_is "a kind that isn't appimage or flatpak" 2 "'deb' is not appimage or flatpak" deb "$app"
status_is "no arguments" 2 "no package kind"
status_is "no artifact" 2 "no artifact" appimage
status_is "two artifacts" 2 "one artifact at a time" appimage "$app" "$app"
status_is "an option with no value" 2 "--version needs a value" appimage "$app" --version
status_is "an artifact that isn't there" 2 "no such file" appimage "$tmp/none.AppImage"
status_is "no version in the name" 2 "no version in its name" appimage "$tmp/oddname.AppImage"
status_is "a flatpak named as an AppImage" 2 "no version in its name" flatpak "$app"
status_is "a commit that is no hash" 2 "--commit xyz" --commit xyz appimage "$app"
status_is "a short hash" 2 "--commit abc12" --commit abc12 appimage "$app"
BW_CONTAINER=$tmp/no-such-engine
export BW_CONTAINER
status_is "no container engine" 3 "no docker or podman" --commit abcdef1 appimage "$app"

# The fake engine: "run" records its arguments and what /check holds, then
# prints $FAKE_RESULT and exits $FAKE_RC (or, with FAKE_HANG, says it runs and
# sleeps); "rm" records its arguments.
cat >"$tmp/bin/engine" <<'EOF'
#!/bin/sh
if [ "$1" = rm ]; then echo "$*" >>"$FAKE_LOG.rm"; exit 0; fi
[ "$1" = run ] || exit 0
shift
printf '%s\n' "$@" >"$FAKE_LOG"
while [ $# -gt 0 ]; do
  if [ "$1" = -v ]; then
    dir=${2%:/check:ro}
    ls "$dir" >"$FAKE_LOG.files"
    [ -r "$dir/check-launch" ] && [ -r "$dir/tux.ans" ] || echo unreadable >>"$FAKE_LOG.files"
  fi
  shift
done
if [ -n "$FAKE_HANG" ]; then : >"$FAKE_LOG.running"; exec sleep 60; fi
[ -z "$FAKE_RESULT" ] || echo "$FAKE_RESULT"
exit "$FAKE_RC"
EOF
chmod +x "$tmp/bin/engine"
BW_CONTAINER=$tmp/bin/engine FAKE_LOG=$tmp/args TMPDIR=$tmp/scratch
export BW_CONTAINER FAKE_LOG TMPDIR
mkdir "$TMPDIR"

FAKE_RC=0 FAKE_RESULT="1.2.3 (abcdef1), 10 checks"
export FAKE_RC FAKE_RESULT
out=$(sh "$script" --commit abcdef1 appimage "$app" 2>/dev/null)
st=$?
if [ "$st" -eq 0 ] && [ "$out" = "PASS appimage blockwright-1.2.3-x86_64.AppImage on ubuntu:24.04: 1.2.3 (abcdef1), 10 checks" ]; then
  ok "a container that exits 0: PASS, exit 0"
else
  bad "a container that exits 0 (exit $st): $out"
fi
if grep -qx 'ubuntu:24.04' "$tmp/args" && grep -qx -- --inside "$tmp/args" && grep -qx appimage "$tmp/args" &&
   grep -qx /check/blockwright-1.2.3-x86_64.AppImage "$tmp/args" && grep -qx 1.2.3 "$tmp/args" &&
   grep -qx abcdef1 "$tmp/args"; then
  ok "the container is given the image, the kind, the artifact, the version and the commit"
else
  bad "the container's arguments: $(tr '\n' ' ' <"$tmp/args")"
fi
if grep -q seccomp "$tmp/args"; then bad "an AppImage's container is unconfined"; else ok "an AppImage's container keeps its seccomp profile"; fi
if [ "$(sort "$tmp/args.files" | tr '\n' ' ')" = "blockwright-1.2.3-x86_64.AppImage check-launch tux.ans " ]; then
  ok "/check holds the artifact, the script and tux.ans, readable"
else
  bad "/check holds: $(tr '\n' ' ' <"$tmp/args.files")"
fi

FAKE_RC=1 FAKE_RESULT="1 of 6 failed: flatpak run: blockwright-cli render"
export FAKE_RC FAKE_RESULT
out=$(sh "$script" --commit abcdef1 --image debian:12 flatpak "$tmp/blockwright-1.2.3-x86_64.flatpak" 2>/dev/null)
st=$?
if [ "$st" -eq 1 ] && [ "$out" = "FAIL flatpak blockwright-1.2.3-x86_64.flatpak on debian:12: 1 of 6 failed: flatpak run: blockwright-cli render" ]; then
  ok "a container that exits 1: FAIL, exit 1"
else
  bad "a container that exits 1 (exit $st): $out"
fi
if grep -qx 'seccomp=unconfined' "$tmp/args" && grep -qx 'systempaths=unconfined' "$tmp/args" && grep -qx debian:12 "$tmp/args"; then
  ok "a Flatpak's container lets bubblewrap make its sandbox, on --image"
else
  bad "a Flatpak's container: $(tr '\n' ' ' <"$tmp/args")"
fi

FAKE_RC=125 FAKE_RESULT=''
export FAKE_RC FAKE_RESULT
out=$(sh "$script" --commit abcdef1 appimage "$app" 2>/dev/null)
st=$?
if [ "$st" -eq 3 ] && [ "$out" = "ERROR appimage blockwright-1.2.3-x86_64.AppImage on ubuntu:24.04: the container exited 125" ]; then
  ok "a container that couldn't start: ERROR, exit 3"
else
  bad "a container that couldn't start (exit $st): $out"
fi
FAKE_RC=3 FAKE_RESULT="apt-get install flatpak failed"
export FAKE_RC FAKE_RESULT
out=$(sh "$script" --version 9.9 --commit abcdef1 flatpak "$app" 2>/dev/null)
st=$?
if [ "$st" -eq 3 ] && [ "$out" = "ERROR flatpak blockwright-1.2.3-x86_64.AppImage on ubuntu:24.04: apt-get install flatpak failed" ]; then
  ok "a setup that failed: ERROR, exit 3; --version stands in for the name's"
else
  bad "a setup that failed (exit $st): $out"
fi
# BW_CHECK_TIMEOUT: validated on the host, handed to the container with -e
BW_CHECK_TIMEOUT=45
export BW_CHECK_TIMEOUT
FAKE_RC=0 FAKE_RESULT="1.2.3 (abcdef1), 10 checks"
export FAKE_RC FAKE_RESULT
sh "$script" --commit abcdef1 appimage "$app" >/dev/null 2>&1
if grep -qx -- -e "$tmp/args" && grep -qx 'BW_CHECK_TIMEOUT=45' "$tmp/args"; then
  ok "BW_CHECK_TIMEOUT is passed into the container with -e"
else
  bad "BW_CHECK_TIMEOUT not passed: $(tr '\n' ' ' <"$tmp/args")"
fi
sh "$script" --commit abcdef1 flatpak "$tmp/blockwright-1.2.3-x86_64.flatpak" >/dev/null 2>&1
if grep -qx 'BW_CHECK_TIMEOUT=45' "$tmp/args" && grep -qx 'seccomp=unconfined' "$tmp/args"; then
  ok "a Flatpak's container gets both BW_CHECK_TIMEOUT and the sandbox options"
else
  bad "a Flatpak's container: $(tr '\n' ' ' <"$tmp/args")"
fi
unset BW_CHECK_TIMEOUT
sh "$script" --commit abcdef1 appimage "$app" >/dev/null 2>&1
if grep -q BW_CHECK_TIMEOUT "$tmp/args"; then bad "BW_CHECK_TIMEOUT passed though unset"; else ok "BW_CHECK_TIMEOUT unset: nothing passed"; fi
for v in 0 000 -5 1.5 abc '' '10 20'; do
  rm -f "$tmp/args"
  BW_CHECK_TIMEOUT=$v
  export BW_CHECK_TIMEOUT
  out=$(sh "$script" --commit abcdef1 appimage "$app" 2>&1 >/dev/null)
  st=$?
  case $out in
    *"BW_CHECK_TIMEOUT=$v is not a positive whole number"*) [ "$st" -eq 2 ] && [ ! -e "$tmp/args" ] && ok "BW_CHECK_TIMEOUT='$v': usage error, exit 2, no container" || bad "BW_CHECK_TIMEOUT='$v': exit $st, container ran: $out" ;;
    *) bad "BW_CHECK_TIMEOUT='$v' (exit $st): $out" ;;
  esac
done
unset BW_CHECK_TIMEOUT
if [ -z "$(ls "$TMPDIR")" ]; then ok "the scratch dirs are removed"; else bad "left in TMPDIR: $(ls "$TMPDIR")"; fi

# A signal stops the run: the container is removed and TMPDIR left empty. A
# background job has SIGINT ignored unless job control is on, and an ignored
# signal can't be trapped, so the run starts under "set -m" where the shell has it.
signal_is() {  # <signal>
  sig=$1
  rm -f "$FAKE_LOG.running" "$FAKE_LOG.rm"
  FAKE_HANG=1 FAKE_RC=0 FAKE_RESULT=''
  export FAKE_HANG FAKE_RC FAKE_RESULT
  set -m 2>/dev/null
  sh "$script" --commit abcdef1 appimage "$app" >/dev/null 2>&1 &
  pid=$!
  set +m 2>/dev/null
  n=0
  while [ ! -e "$FAKE_LOG.running" ] && [ "$n" -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
  kill -"$sig" "$pid"
  n=0
  while kill -0 "$pid" 2>/dev/null && [ "$n" -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
  if kill -0 "$pid" 2>/dev/null; then
    bad "SIG$sig: the run goes on"
    kill -KILL "$pid" 2>/dev/null
  elif grep -q "rm -f check-launch-$pid" "$FAKE_LOG.rm" 2>/dev/null && [ -z "$(ls "$TMPDIR")" ]; then
    ok "SIG$sig: the container is removed and the scratch dir with it"
  else
    bad "SIG$sig: rm calls: $(cat "$FAKE_LOG.rm" 2>/dev/null); left in TMPDIR: $(ls "$TMPDIR")"
  fi
  wait "$pid" 2>/dev/null
  unset FAKE_HANG
}
# Is SIGINT deliverable to a background job here? (dash without a terminal
# has no job control: then it's skipped, and SIGTERM and SIGHUP share the trap.)
set -m 2>/dev/null
sh -c 'kill -INT $$; echo survived' >"$tmp/probe" 2>&1 &
wait $!
set +m 2>/dev/null
if [ -s "$tmp/probe" ]; then
  ok "SIGINT: not deliverable to a background job in this shell; the test is skipped"
else
  signal_is INT
fi
signal_is TERM
signal_is HUP

# The in-container checks, run on this machine in place of the container: a
# fake AppImage (a shell script), a fake ldd and flatpak, BW_CHECK_DIR for
# /check and a 2-second limit. Needs timeout (GNU coreutils, FreeBSD).
if command -v timeout >/dev/null 2>&1; then
  mkdir "$tmp/chk" "$tmp/fakebin"
  echo tux >"$tmp/chk/tux.ans"
  cat >"$tmp/fakebin/ldd" <<'EOF'
#!/bin/sh
case $FAKE_LDD in
  glibc) echo "$1: /lib/x86_64-linux-gnu/libc.so.6: version \`GLIBC_2.99' not found (required by $1)" ;;
  lib) echo "	libgone.so.1 => not found" ;;
esac
echo "	libc.so.6 => /lib/libc.so.6 (0x1)"
EOF
  cat >"$tmp/fakebin/flatpak" <<'EOF'
#!/bin/sh
case $* in
  *remote-add*) exit 0 ;;
  *install*) exec sleep 30 ;;
esac
exit 1
EOF
  chmod +x "$tmp/fakebin/ldd" "$tmp/fakebin/flatpak"
  # a fake AppImage: answers --version unless FAKE_APP_HANG; --appimage-extract
  # writes squashfs-root/AppRun (this script) and an ELF file beside it
  cat >"$tmp/chk/app" <<'EOF'
#!/bin/sh
[ -z "$FAKE_APP_HANG" ] || exec sleep 30
[ -z "$FAKE_APP_DEAF" ] || { trap '' TERM; sleep 30; exit 0; }
case $* in
  *--appimage-extract) [ -z "$FAKE_EXTRACT_HANG" ] || exec sleep 30
    [ -z "$FAKE_EXTRACT_KILL" ] || kill -9 $$
    mkdir -p squashfs-root && cp "$0" squashfs-root/AppRun && printf '\177ELF' >squashfs-root/elf.so && exit 0 ;;
  *--version) [ -z "$FAKE_APP_KILL" ] || kill -9 $$ ;;
  *) exit 1 ;;
esac
case $* in *--cli*) echo "blockwright-cli 1.2.3 (abcdef1)" ;; *) echo "blockwright 1.2.3 (abcdef1)" ;; esac
EOF
  chmod +x "$tmp/chk/app"
  run_checks() {  # <kind> <artifact>: output in $out, exit in $st
    st=0
    out=$(PATH=$tmp/fakebin:$PATH BW_CHECK_DIR=$tmp/chk BW_CHECK_TIMEOUT=2 sh "$script" --checks "$1" "$2" 1.2.3 abcdef1 2>&1) || st=$?
  }

  FAKE_LDD=glibc run_checks appimage "$tmp/chk/app"
  case $out in
    *"FAIL extracted: libraries or symbol versions not found"*"GLIBC_2.99' not found"*) ok "ldd: a version 'GLIBC_...' not found line fails the check" ;;
    *) bad "ldd, a GLIBC line (exit $st): $out" ;;
  esac
  FAKE_LDD=lib run_checks appimage "$tmp/chk/app"
  case $out in
    *"FAIL extracted: libraries or symbol versions not found"*"libgone.so.1"*) ok "ldd: a '=> not found' line still fails the check" ;;
    *) bad "ldd, a missing library (exit $st): $out" ;;
  esac
  FAKE_LDD=ok run_checks appimage "$tmp/chk/app"
  case $out in
    *"ok   extracted: ldd finds every library"*) ok "ldd: a clean report passes the check" ;;
    *) bad "ldd, a clean report (exit $st): $out" ;;
  esac

  FAKE_LDD=ok FAKE_APP_HANG=1 run_checks appimage "$tmp/chk/app"
  case $out in
    *"FAIL extract-and-run: blockwright --version timed out after 2s"*)
      [ "$st" -eq 1 ] && ok "a program that hangs: its check FAILs on the timeout, exit 1" || bad "a hang exits $st: $out" ;;
    *) bad "a hanging program (exit $st): $out" ;;
  esac
  # a program killed outright is no timeout: timeout exits 137 at once
  FAKE_LDD=ok FAKE_APP_KILL=1 run_checks appimage "$tmp/chk/app"
  case $out in
    *"timed out"*) bad "a killed program is reported as a timeout: $out" ;;
    *"FAIL extract-and-run: blockwright --version killed by signal 9"*)
      [ "$st" -eq 1 ] && ok "a program killed by SIGKILL: killed by signal 9, not a timeout, exit 1" || bad "a kill exits $st: $out" ;;
    *) bad "a killed program (exit $st): $out" ;;
  esac
  # a program that ignores SIGTERM is SIGKILLed by timeout -k after the
  # limit: that is a real timeout although the status is 137 too
  FAKE_LDD=ok FAKE_APP_DEAF=1 run_checks appimage "$tmp/chk/app"
  case $out in
    *"FAIL extract-and-run: blockwright --version timed out after 2s"*) ok "a program that ignores SIGTERM: timed out after 2s (status 137 after the limit)" ;;
    *) bad "a program ignoring SIGTERM (exit $st): $out" ;;
  esac
  FAKE_LDD=ok FAKE_EXTRACT_HANG=1 run_checks appimage "$tmp/chk/app"
  case $out in
    *"FAIL --appimage-extract timed out after 2s"*) ok "--appimage-extract that hangs: timed out, not 'left no squashfs-root/AppRun'" ;;
    *) bad "a hanging --appimage-extract (exit $st): $out" ;;
  esac
  FAKE_LDD=ok FAKE_EXTRACT_KILL=1 run_checks appimage "$tmp/chk/app"
  case $out in
    *"FAIL --appimage-extract killed by signal 9"*) ok "--appimage-extract killed: killed by signal 9" ;;
    *) bad "a killed --appimage-extract (exit $st): $out" ;;
  esac
  run_checks flatpak "$tmp/chk/app"
  case $out in
    *"timed out after 2s"*) [ "$st" -eq 3 ] && ok "a flatpak install that hangs: timeout, exit 3" || bad "a hung install exits $st: $out" ;;
    *) bad "a hung flatpak install (exit $st): $out" ;;
  esac
else
  ok "no timeout(1) on this machine: the in-container checks' tests are skipped"
fi

[ "$fails" -eq 0 ]
