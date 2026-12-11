#!/usr/bin/env bash
# scripts/check-install without docker or the network: its arguments, the
# line it reports per target and its exit status, against stand-in docker,
# curl and git commands on PATH.
# Usage: check_install_test.sh <scripts/check-install> <work dir>
set -u
script=$1
work=$2
rm -rf "$work" && mkdir -p "$work/bin" || exit 1
fails=0
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }

# expect <status> <command...>: runs it, output in $out
expect() {
  local want=$1; shift
  out=$("$@" 2>&1); local got=$?
  [[ $got == "$want" ]] || fail "$* exited $got, not $want: $out"
}

# --- arguments, before any tool is needed
expect 0 sh "$script" --help
for t in arch arch-pkgbuild ubuntu fedora fedora44 debian debian12 ubuntu24.04; do
  grep -q "^  $t " <<<"$out" || fail "--help doesn't list $t"
done
expect 2 sh "$script"
expect 2 sh "$script" --bogus arch
grep -q 'unknown option: --bogus' <<<"$out" || fail "no message for --bogus: $out"
expect 2 sh "$script" nosuchdistro
grep -q 'unknown target: nosuchdistro' <<<"$out" || fail "no message for an unknown target: $out"
expect 2 sh "$script" --jobs 0 debian
expect 2 sh "$script" --version

# --- stand-ins. curl: the AUR has nothing, the release has everything but a
# PKGBUILD, the PPA and the Copr have the package.
cat >"$work/bin/curl" <<'EOF'
#!/bin/sh
# FAKE_CURL=down: the network is unreachable (curl's exit 7, status 000)
out= want= fflag=
while [ $# -gt 0 ]; do
  case $1 in
    -o) out=$2; shift ;;
    -w) want=1; shift ;;
    --*) ;;
    -*f*) fflag=1 ;;
    -*) ;;
    *) url=$1 ;;
  esac
  shift
done
if [ "${FAKE_CURL-}" = down ]; then
  echo "curl: (7) Failed to connect" >&2
  [ -n "$want" ] && printf 000
  exit 7
fi
code=200
case $url in
  *aur.archlinux.org*) body='{"resultcount":0,"results":[]}' ;;
  */releases/latest) body='{"id":1,"tag_name":"v9.9.9","name":"x"}' ;;
  */PKGBUILD) code=404 body= ;;
  *) body= ;;
esac
[ -n "$fflag" ] && [ "$code" -ge 400 ] && exit 22
if [ -n "$out" ] && [ "$out" != /dev/null ]; then
  case $url in
    *Packages.gz) printf 'Package: blockwright\nVersion: 9.9.9-1\n' | gzip -c >"$out" ;;
    *) printf '%s' "$body" >"$out" ;;
  esac
elif [ -z "$out" ]; then
  printf '%s\n' "$body"
fi
[ -n "$want" ] && printf '%s' "$code"
exit 0
EOF
cat >"$work/bin/git" <<'EOF'
#!/bin/sh
printf '1111111111111111111111111111111111111111\trefs/tags/v9.9.9\n'
printf 'abcdef0123456789abcdef0123456789abcdef01\trefs/tags/v9.9.9^{}\n'
EOF
# docker: each target's container ends as its name says; debian12 prints a step
# and exits 0 with no RESULT; ubuntu24.04 does too but is still running after
# `start -a` returns (the CLI detached on Ctrl-C)
cat >"$work/bin/docker" <<'EOF'
#!/bin/sh
echo "docker $*" >>"$FAKE_LOG"
case $1 in
  info|pull|cp|rm|rmi) exit 0 ;;
  image) exit 1 ;;
  inspect)
    for a; do name=$a; done
    [ "${name#bw-check-install-ubuntu24.04-}" != "$name" ] && echo true || echo false
    exit 0 ;;
  create)
    for a; do case $a in BW_VERSION=*|BW_COMMIT=*) echo "$a" >>"$FAKE_LOG" ;; esac; done
    exit 0 ;;
  start)
    for a; do name=$a; done
    t=${name#bw-check-install-}; t=${t%-*}
    case $t in
      debian) echo "== apt install"; echo "RESULT: blockwright 9.9.9 (abcdef0)  the.deb"; exit 0 ;;
      debian12|ubuntu24.04) echo "== apt-get update"; exit 0 ;;
      fedora44) echo "== dnf install"; exit 3 ;;
      fedora) echo "== dnf install blockwright"; echo "FAIL: no such package"; exit 1 ;;
      ubuntu) echo "== add-apt-repository"; echo "NOT-PUBLISHED: the PPA has no blockwright for this release"; exit 3 ;;
    esac
    exit 9 ;;
esac
exit 0
EOF
chmod +x "$work/bin/"*
export PATH="$work/bin:$PATH" FAKE_LOG="$work/docker.log"
logs=$work/logs

expect 0 sh "$script" --log-dir "$logs" debian
[[ $out == "debian         ok             blockwright 9.9.9 (abcdef0)  the.deb" ]] || fail "debian's line: $out"
grep -q '^BW_VERSION=9.9.9$' "$FAKE_LOG" || fail "the latest release's version isn't passed on"
grep -q '^BW_COMMIT=abcdef0123456789abcdef0123456789abcdef01$' "$FAKE_LOG" ||
  fail "the tag's peeled commit isn't passed on"
grep -q '^docker pull -q debian:13$' "$FAKE_LOG" || fail "debian doesn't pull debian:13"
grep -q -- '--cpus 4 --memory 8g' "$FAKE_LOG" || fail "the container isn't limited by default"

# not published, on the host (the AUR, the release's PKGBUILD): no container
: >"$FAKE_LOG"
expect 3 sh "$script" --log-dir "$logs" arch arch-pkgbuild
grep -q '^arch  *not published  *the AUR has no blockwright$' <<<"$out" || fail "fedora44 line: $out"
grep -q '^arch-pkgbuild  *not published  *v9.9.9 has no PKGBUILD$' <<<"$out" || fail "arch-pkgbuild's line: $out"
! grep -q 'docker create' "$FAKE_LOG" || fail "a container was made for an unpublished target"

# not published, in the container
expect 3 sh "$script" --log-dir "$logs" --version 9.9.9 ubuntu debian
grep -q '^ubuntu  *not published  *the PPA has no blockwright for this release$' <<<"$out" || fail "ubuntu's line: $out"
grep -q '^debian  *ok ' <<<"$out" || fail "debian isn't ok beside ubuntu: $out"

# a failure wins over not published, names its step and keeps its log
expect 1 sh "$script" --log-dir "$logs" --jobs 2 --memory 3g ubuntu fedora debian
grep -q "^fedora  *FAIL  *dnf install blockwright: no such package  (log: $logs/fedora.log)$" <<<"$out" ||
  fail "fedora's line: $out"
[[ $(grep -c . <<<"$out") == 3 ]] || fail "not one line per target: $out"
grep -q -- '--cpus 2 --memory 3g' "$FAKE_LOG" || fail "--jobs and --memory aren't the container's limits"
grep -q '^== dnf install blockwright$' "$logs/fedora.log" || fail "fedora's log hasn't the container's output"

# a container that ends 0 with no RESULT isn't ok
expect 1 sh "$script" --log-dir "$logs" --version 9.9.9 debian12
grep -q "^debian12  *FAIL  *apt-get update: no result  (log: $logs/debian12.log)$" <<<"$out" ||
  fail "debian12's line: $out"
! grep -q ' ok ' <<<"$out" || fail "a run with no RESULT reported ok: $out"

# a container that exits 3 without a NOT-PUBLISHED line is a failure
expect 1 sh "$script" --log-dir "$logs" --version 9.9.9 fedora44
grep -q '^fedora44  *FAIL  *dnf install: exited 3' <<<"$out" || fail "fedora44 line: $out"

# an interrupt (docker start -a returns 0 with the container still running)
# stops the run with 130, removes the container, and checks no later target
: >"$FAKE_LOG"
expect 130 sh "$script" --log-dir "$logs" --version 9.9.9 ubuntu24.04 debian
! grep -q ' ok ' <<<"$out" || fail "an interrupted run reported ok: $out"
grep -q '^docker rm -f bw-check-install-ubuntu24.04-' "$FAKE_LOG" || fail "the interrupted container isn't removed"
! grep -q 'bw-check-install-debian-' "$FAKE_LOG" || fail "a target ran after the interrupt"

# a network error isn't "not published": it fails the target, with no container
: >"$FAKE_LOG"
FAKE_CURL=down expect 1 sh "$script" --log-dir "$logs" --version 9.9.9 arch arch-pkgbuild ubuntu fedora debian debian12
! grep -q 'not published' <<<"$out" || fail "a network error was reported as not published: $out"
[[ $(grep -c ' FAIL ' <<<"$out") == 6 ]] || fail "not a FAIL per target on a network error: $out"
! grep -q 'docker create' "$FAKE_LOG" || fail "a container was made with no network"

# --rmi removes a pulled image, which the stand-in says wasn't there before
: >"$FAKE_LOG"
expect 0 sh "$script" --log-dir "$logs" --rmi debian
grep -q '^docker rmi debian:13$' "$FAKE_LOG" || fail "--rmi doesn't remove the image"

# the script that runs in the containers is plain sh
awk "/<<'INNER'/ { f = 1; next } /^INNER\$/ { f = 0 } f" "$script" >"$work/inner.sh"
[[ -s $work/inner.sh ]] || fail "no inner script found"
sh -n "$work/inner.sh" || fail "the inner script doesn't parse"

if ((fails)); then echo "$fails failure(s)"; exit 1; fi
echo "check-install: all checks passed"
