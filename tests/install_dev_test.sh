#!/usr/bin/env bash
# install-dev path guards: install_dev_test.sh <scripts/install-dev> <scratch dir>
#
# Runs against a throwaway HOME, with rm, git, cmake, tar, mv, ln and mkdir
# replaced by stubs that log and fail, so a guard that lets a path through
# can't delete or build anything: the stub log shows it instead.
set -uo pipefail
script=$1 tmp=$2
rm -rf "$tmp" && mkdir -p "$tmp"
tmp=$(cd -P "$tmp" && pwd -P)
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }

home=$tmp/home
mkdir -p "$home/.cache/dw" "$home/.local/opt" "$tmp/stubs" "$tmp/outside"
echo keep > "$home/canary"
echo keep > "$tmp/outside/canary"
ln -s / "$home/.cache/dw/root-link"
log=$tmp/stub.log
for cmd in rm git cmake tar mv ln mkdir nice; do
  printf '#!/bin/sh\necho "%s $*" >> "%s"\nexit 97\n' "$cmd" "$log" > "$tmp/stubs/$cmd"
  chmod +x "$tmp/stubs/$cmd"
done

# refused <name> <args...>: install-dev exits 2 with a refusal and runs nothing
refused() {
  local name=$1; shift
  : > "$log"
  local out st
  out=$(HOME=$home PATH=$tmp/stubs:$PATH bash "$script" "$@" 2>&1); st=$?
  if [[ $st -ne 2 ]]; then bad "$name: exit $st, wanted 2: $out"; return; fi
  if ! grep -q 'refusing' <<<"$out"; then bad "$name: no refusal message: $out"; return; fi
  if [[ -s $log ]]; then bad "$name: ran commands: $(tr '\n' ';' < "$log")"; return; fi
  ok "$name"
}

# accepted <name> <args...>: --check-paths passes the guard and runs nothing
accepted() {
  local name=$1; shift
  : > "$log"
  local out st
  out=$(HOME=$home PATH=$tmp/stubs:$PATH bash "$script" --check-paths "$@" 2>&1); st=$?
  if [[ $st -ne 0 ]]; then bad "$name: exit $st, wanted 0: $out"; return; fi
  if [[ -s $log ]]; then bad "$name: ran commands: $(tr '\n' ';' < "$log")"; return; fi
  ok "$name"
}

refused "--build-dir ''" --build-dir ''
refused "--build-dir /" --build-dir /
refused "--build-dir \$HOME" --build-dir "$home"
refused "--build-dir ~/.cache/dw itself" --build-dir "$home/.cache/dw"
refused "--build-dir outside ~/.cache/dw" --build-dir "$tmp/outside"
refused "--build-dir climbing out with .." --build-dir "$home/.cache/dw/../.."
refused "--build-dir through a symlink to /" --build-dir "$home/.cache/dw/root-link"
refused "--prefix ''" --prefix ''
refused "--prefix /" --prefix /
refused "--prefix \$HOME" --prefix "$home"
refused "--prefix ~/.local/opt itself" --prefix "$home/.local/opt"
refused "--prefix outside ~/.local/opt" --prefix "$tmp/outside"
refused "--bin-dir ''" --bin-dir ''
refused "--bin-dir /" --bin-dir /
refused "--bin-dir \$HOME" --bin-dir "$home"
refused "--bin-dir \$HOME/" --bin-dir "$home/"
refused "--bin-dir outside \$HOME" --bin-dir "$tmp/outside"
refused "--bin-dir climbing out with .." --bin-dir "$home/.local/bin/../../.."
refused "--bin-dir through a symlink to /" --bin-dir "$home/.cache/dw/root-link/bin"
refused "--apps-dir ''" --apps-dir ''
refused "--apps-dir /" --apps-dir /
refused "--apps-dir \$HOME" --apps-dir "$home"
refused "--apps-dir outside \$HOME" --apps-dir "$tmp/outside"
refused "--apps-dir climbing out with .." --apps-dir "$home/.local/share/applications/../../../.."
refused "--apps-dir through a symlink to /" --apps-dir "$home/.cache/dw/root-link/apps"
refused "--bin-dir with a line break" --bin-dir "$home/a
b"
refused "--prefix with a line break" --prefix "$home/.local/opt/a
b"
refused "--prefix with a line break, then a key" --prefix "$home/.local/opt/a
Exec=/bin/true"
accepted "default paths" 
accepted "build dir and prefix inside their roots" --build-dir "$home/.cache/dw/x-build" --prefix "$home/.local/opt/x"
accepted "bin dir below \$HOME" --bin-dir "$home/.local/bin"
accepted "apps dir below \$HOME" --apps-dir "$home/.local/share/applications"
out=$(HOME=$home PATH=$tmp/stubs:$PATH bash "$script" --check-paths 2>&1)
if grep -qx "apps-dir:  $home/.local/share/applications" <<<"$out"; then
  ok "the default apps dir is ~/.local/share/applications"
else
  bad "default apps dir: $out"
fi

# A symlinked root, or a symlink on the way to it from $HOME, is refused even
# when the path given looks inside it: with ~/.local/opt -> $HOME,
# --prefix ~/.local/opt/projects would resolve to ~/projects.
symlinked() { # <name> <dir to replace with a symlink to $HOME> <args...>
  local name=$1 dir=$2; shift 2
  mv "$dir" "$dir.real"
  ln -s "$home" "$dir"
  refused "$name" "$@"
  rm "$dir" && mv "$dir.real" "$dir"
}
mkdir -p "$home/projects" "$home/.ssh"
symlinked "~/.local/opt a symlink" "$home/.local/opt" --prefix "$home/.local/opt/projects"
symlinked "~/.local a symlink" "$home/.local" --prefix "$home/.local/opt/projects"
symlinked "~/.cache/dw a symlink" "$home/.cache/dw" --build-dir "$home/.cache/dw/.ssh"
symlinked "~/.cache a symlink" "$home/.cache" --build-dir "$home/.cache/dw/.ssh"
symlinked "~/.local/opt a symlink, default paths" "$home/.local/opt"

if [[ -f $home/canary && -f $tmp/outside/canary && -d $home/.cache/dw && -d $home/.local/opt ]]; then
  ok "nothing was deleted"
else
  bad "something was deleted"
fi

# Two installs on one build dir run one after the other. A git stub stands in
# for the build: it logs a start, sleeps, logs an end and fails, so the logs
# show whether the runs overlapped. Each case runs once with flock(1) on PATH
# (where there is one) and once on a PATH without it (the python3 lock).
lockhome=$tmp/lockhome
mkdir -p "$lockhome/.cache/dw" "$lockhome/.local/opt"
lockdir=$lockhome/.cache/dw/blockwright-dev-build.lock.d
lockbin=$tmp/lockbin
mkdir -p "$lockbin"
for cmd in bash dirname mkdir cat rm sleep realpath uname python3 env; do
  p=$(command -v "$cmd") && ln -sf "$p" "$lockbin/$cmd"
done
flockdir=
if command -v flock >/dev/null 2>&1; then flockdir=$(dirname "$(command -v flock)"); fi
llog=$tmp/lock.log

# git_stub <bin dir> <seconds>: git logs start, sleeps, logs end and fails
git_stub() {
  printf '#!/bin/sh\necho "start $$" >> "%s"\nsleep %s\necho "end $$" >> "%s"\nexit 97\n' \
    "$llog" "$2" "$llog" > "$1/git"
  chmod +x "$1/git"
}
# order: the log's start/end sequence
order() { cut -d' ' -f1 "$llog" | tr '\n' ' '; }
# each <fn> <name>: run <fn> <name> <PATH> with flock(1) and without
each() {
  if [[ -n $flockdir ]]; then "$1" "$2 (flock)" "$lockbin:$flockdir"; fi
  "$1" "$2 (python3)" "$lockbin"
}

overlap_check() { # <name> <PATH>
  rm -f "$llog"; git_stub "$lockbin" 2
  HOME=$lockhome PATH=$2 bash "$script" --ref x >/dev/null 2>&1 &
  HOME=$lockhome PATH=$2 bash "$script" --ref x >/dev/null 2>&1 &
  wait
  if [[ $(order) == "start end start end " ]]; then ok "$1"; else bad "$1: runs overlapped: $(order)"; fi
}
each overlap_check "two installs serialise"

# A stale lock left by a killed run, and two runs waiting on it: they still
# take turns. The rm stub holds every removal of the stale lock until two
# waiters have reached it, then lets the second through half a second after
# the first, which is the interleaving where both took a dead run's lock over.
racebin=$tmp/racebin
rm -rf "$racebin" && mkdir -p "$racebin"
for cmd in bash dirname mkdir cat sleep realpath uname python3 env; do
  p=$(command -v "$cmd") && ln -sf "$p" "$racebin/$cmd"
done
rmreal=$(command -v rm) mkreal=$(command -v mkdir) slreal=$(command -v sleep)
cat > "$racebin/rm" <<STUB
#!/bin/sh
both() { set -- "$tmp"/rm-arrived.*; [ \$# -ge 2 ]; }
case "\$*" in
  *.lock.d*)
    $mkreal "$tmp/rm-arrived.\$\$"
    i=0
    while ! both && [ \$i -lt 50 ]; do i=\$((i + 1)); $slreal 0.1; done
    $mkreal "$tmp/rm-first" 2>/dev/null || $slreal 0.5 ;;
esac
exec $rmreal "\$@"
STUB
chmod +x "$racebin/rm"
sh -c 'exit 0' & wait; deadpid=$!
stale_race() { # <name> <PATH>
  rm -f "$llog"; rm -rf "$tmp"/rm-arrived.* "$tmp/rm-first" "$lockdir"; git_stub "$racebin" 2
  mkdir "$lockdir" && echo "$deadpid" > "$lockdir/pid"
  HOME=$lockhome PATH=$2 bash "$script" --ref x >/dev/null 2>&1 &
  HOME=$lockhome PATH=$2 bash "$script" --ref x >/dev/null 2>&1 &
  wait
  if [[ $(order) == "start end start end " ]]; then ok "$1"; else bad "$1: runs overlapped: $(order)"; fi
}
stale_race "two waiters on a dead run's lock take turns (python3)" "$racebin"
rm -rf "$lockdir" "$tmp"/rm-arrived.* "$tmp/rm-first"

# A lock left with no owner recorded (a run killed just after taking it) does
# not hold up the next run. Waits up to 20 s for the run to reach git.
ownerless() { # <name> <PATH>
  rm -f "$llog"; rm -rf "$lockdir"; git_stub "$lockbin" 0
  mkdir "$lockdir"
  HOME=$lockhome PATH=$2 bash "$script" --ref x >/dev/null 2>&1 &
  local pid=$! i=0
  while [[ ! -s $llog && $i -lt 200 ]]; do sleep 0.1; i=$((i + 1)); done
  if [[ -s $llog ]]; then ok "$1"; else bad "$1: still waiting after 20 s"; kill "$pid" 2>/dev/null; fi
  wait "$pid"
  rm -rf "$lockdir"
}
each ownerless "a lock with no owner does not block"

# A child that detaches (git's background auto-gc) does not keep the lock once
# the run has ended: the next run starts without waiting.
detached() { # <name> <PATH>
  rm -f "$llog" "$tmp/detached.pid"
  printf '#!/bin/sh\n( exec 0</dev/null 1>/dev/null 2>&1; exec sleep 15 ) &\necho $! > "%s"\nexit 97\n' \
    "$tmp/detached.pid" > "$lockbin/git"
  chmod +x "$lockbin/git"
  HOME=$lockhome PATH=$2 bash "$script" --ref x >/dev/null 2>&1
  git_stub "$lockbin" 0
  local err start=$SECONDS
  err=$(HOME=$lockhome PATH=$2 bash "$script" --ref x 2>&1 >/dev/null)
  if [[ $err == *waiting* ]]; then bad "$1: waited $((SECONDS - start)) s for a detached child"; else ok "$1"; fi
  kill "$(cat "$tmp/detached.pid")" 2>/dev/null
}
# The cases above run the script with the bash that comes first on their PATH
# ($lockbin/bash), not the bash running this test, so that is the one to test.
bash_ok() { # <bash>: true when it is bash 4 or later
  local v
  v=$("$1" -c 'echo "${BASH_VERSINFO:-0}"' 2>/dev/null) || return 1
  [ "${v:-0}" -ge 4 ] 2>/dev/null
}
if bash_ok "$lockbin/bash"; then
  each detached "a detached child does not hold the lock"
else
  echo "skip a detached child does not hold the lock: $lockbin/bash is older than bash 4"
fi
# the gate itself: a bash 3 first on PATH is not ok, even under a bash 5 test
mkdir -p "$tmp/fakebash3"
printf '#!/bin/sh\necho 3\n' > "$tmp/fakebash3/bash"
chmod +x "$tmp/fakebash3/bash"
if bash_ok "$tmp/fakebash3/bash"; then bad "bash 3 first on PATH is not skipped"; else ok "bash 3 first on PATH is skipped"; fi

# Under bash older than 4 the script refuses (exit 2) instead of running with a
# lock a detached child could hold. Needs a bash 3 binary on PATH.
bash3=
for b in $(type -ap bash 2>/dev/null) /bin/bash; do
  if [ -x "$b" ] && "$b" -c '[ "${BASH_VERSINFO:-0}" -lt 4 ]' 2>/dev/null; then bash3=$b; break; fi
done
if [ -n "$bash3" ]; then
  : > "$log"
  out=$(HOME=$home PATH=$tmp/stubs:$PATH "$bash3" "$script" --check-paths 2>&1); st=$?
  if [[ $st -eq 2 && $out == *"bash 4.0 or later"* && ! -s $log ]]; then ok "refuses under bash 3"; else bad "refuses under bash 3 (status $st): $out"; fi
else
  echo "skip refuses under bash 3: no bash older than 4 on PATH"
fi

# Run by a shell that isn't bash, the refusal says to use bash, not to install one.
for sh in dash zsh ksh mksh; do
  shbin=$(command -v "$sh") || continue
  : > "$log"
  out=$(HOME=$home PATH=$tmp/stubs:$PATH "$shbin" "$script" --check-paths 2>&1); st=$?
  if [[ $st -eq 2 && $out == *"run it with bash 4.0 or later"* && $out != *unknown* && $out != *macOS* && ! -s $log ]]; then
    ok "refuses under $sh and says to use bash"
  else
    bad "refuses under $sh (status $st): $out"
  fi
done

rm -f "$home/.cache/dw/root-link"
echo "$fails failure(s)"
[[ $fails -eq 0 ]]
