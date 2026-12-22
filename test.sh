#!/bin/sh
set -eu
gitlet="$PWD/gitlet"
tmp=$(mktemp -d "$PWD/test.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/a" "$tmp/b"
g() { "$gitlet" "$@"; }
reject() {
    if g "$@" >/dev/null 2>&1; then
        echo "unexpected success: $*" >&2
        exit 1
    fi
}
cd "$tmp/a"
reject status
g init
reject init
reject commit empty
reject add ../test.sh
echo Hello > test.txt
g add test.txt
echo changed > test.txt
g commit "Add test.txt"
g status | grep 'test.txt (modified)'
g checkout -- test.txt
test "$(cat test.txt)" = Hello
first=$(g find "Add test.txt")
g branch dev
echo master > 'two words'
g add 'two words'
g commit second
g checkout dev
test ! -e 'two words'
echo local > 'two words'
reject checkout master
test "$(cat 'two words')" = local
rm 'two words'
echo dev > test.txt
g add test.txt
g commit third
g checkout master
g merge dev
test "$(cat test.txt)" = dev
test "$(cat 'two words')" = master
g log | grep 'Merge:'
g branch side
echo one > test.txt
g add test.txt
g commit left
g checkout side
echo two > test.txt
g add test.txt
g commit right
g checkout master
g merge side
grep -q '^<<<<<<< HEAD' test.txt
grep -q '^two$' test.txt
g checkout "$first" -- test.txt
reject reset "$first"
g add test.txt
g commit resolve
g rm test.txt
g commit removed
test ! -e test.txt
g rm-branch side
reject rm-branch master
dd if=/dev/zero of=bin bs=8192 count=1 2>/dev/null
g add bin
g commit binary
echo x >> bin
reject add bin
g checkout -- bin
test "$(wc -c < bin)" -eq 8192
: > empty
g add empty
g commit empty-file
g global-log | grep 'initial commit'
(cd ../b && g init)
g add-remote origin ../b/.gitlet
g push origin master
cmp bin ../b/bin
(cd ../b && echo remote > remote && g add remote && g commit remote)
reject push origin master
g fetch origin master
test ! -f remote
g pull origin master
test "$(cat remote)" = remote
echo new > local
g add local
g commit unpublished
echo user > ../b/remote
reject push origin master
test "$(cat ../b/remote)" = user
test ! -e "../b/.gitlet/commits/$(g find unpublished)"
g rm-remote origin
reject fetch origin master
g reset "$first"
test "$(cat test.txt)" = Hello
test ! -e bin
echo 'PASS'
