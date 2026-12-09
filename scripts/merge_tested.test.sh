#!/usr/bin/env bash
# Self-test of merge_tested.sh (issue #16 item 2) in a temporary git repository with a stub gh: no network,
# nothing outside the temporary directory, a few seconds.
#   bash scripts/merge_tested.test.sh          run it after every change to merge_tested.sh
set -u
SCRIPT=$(cd "$(dirname "$0")" && pwd)/merge_tested.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/merge_tested_test.XXXXXX")
trap 'rm -rf "$T"' EXIT
mkdir "$T/bin" "$T/home"
# No user or system git configuration (signing, hooks, autocrlf) in the test repositories.
export HOME="$T/home" GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=test GIT_AUTHOR_EMAIL=test@example.invalid
export GIT_COMMITTER_NAME=test GIT_COMMITTER_EMAIL=test@example.invalid
export GH_RUNS="$T/runs" GH_LOG="$T/gh.log"
: > "$GH_RUNS"

# The stub answers "run view" and "run list" from $GH_RUNS (lines "<id> <conclusion> <branch> <sha>", newest
# first) in the formats merge_tested.sh asks for with --jq, and logs every call.
cat > "$T/bin/gh" << 'EOF'
#!/usr/bin/env bash
echo "$*" >> "$GH_LOG"
case "$1 $2" in
    "run view")
        while read -r id c b s; do
            if [ "$id" = "$3" ]; then echo "$b $s $c"; exit 0; fi
        done < "$GH_RUNS"
        echo "could not find any workflow run with ID $3" >&2
        exit 1 ;;
    "run list")
        shift 2
        wf= br= st=
        while [ $# -gt 0 ]; do
            case $1 in --workflow) wf=$2; shift ;; --branch) br=$2; shift ;; --status) st=$2; shift ;; esac
            shift
        done
        [ "$wf" = fork-build.yml ] || { echo "stub gh: workflow '$wf'" >&2; exit 1; }
        while read -r id c b s; do
            if [ "$b" = "$br" ] && { [ -z "$st" ] || [ "$c" = "$st" ]; }; then echo "$id $b $s $c"; fi
        done < "$GH_RUNS"
        exit 0 ;;
esac
echo "stub gh: unexpected: $*" >&2
exit 1
EOF
chmod +x "$T/bin/gh"
PATH="$T/bin:$PATH"

O="$T/origin.git" R="$T/dev" M="$T/mrg"
git -c init.defaultBranch=main init -q --bare "$O"
git -C "$O" symbolic-ref HEAD refs/heads/main
git -c init.defaultBranch=main init -q "$R"
git -C "$R" symbolic-ref HEAD refs/heads/main
git -C "$R" remote add origin "$O"

put() {   # put <path> <text>: write a file of the development repository
    mkdir -p "$(dirname "$R/$1")"
    printf '%s\n' "$2" > "$R/$1"
}
commit() {   # commit everything, print the commit
    git -C "$R" add -A && git -C "$R" commit -q -m "$1" && git -C "$R" rev-parse HEAD
}
start() {   # a new branch from origin/main
    git -C "$R" fetch -q origin && git -C "$R" switch -q -c "$1" origin/main
}
push() { git -C "$R" push -q origin "$1"; }
run_ok() {   # run_ok <id> <conclusion> <branch> <sha>: a CI run, newest first like gh run list
    { echo "$1 $2 $3 $4"; cat "$GH_RUNS"; } > "$T/runs.new" && mv "$T/runs.new" "$GH_RUNS"
}
main_of() { git -C "$O" rev-parse refs/heads/main; }
tree_of() { git -C "$O" rev-parse "$1^{tree}"; }
mt() {   # merge_tested.sh in the merge clone; output in $T/out, gh calls in $GH_LOG
    : > "$GH_LOG"
    (cd "$M" && bash "$SCRIPT" "$@") > "$T/out" 2>&1
}
has() { grep -qF -- "$1" "$T/out"; }

pass=0
fail=0
check() {   # check <what> <command...>: the command must succeed
    local what=$1
    shift
    if "$@" > /dev/null 2>&1; then
        pass=$((pass + 1))
    else
        fail=$((fail + 1))
        echo "FAIL: $what"
        sed 's/^/    | /' "$T/out"
    fi
}
same() { [ "$1" = "$2" ]; }

for f in CMakeLists.txt main.cpp icons.qrc help/x.md docs/design.md AGENTS.md CLAUDE.md PROJECT_STATUS.md \
    reports/Development/SESSION_HANDOFF.md reports/D0_tests/test.cpp; do
    put "$f" "first $f"
done
commit "base" > /dev/null
push main
git clone -q "$O" "$M"

# Docs branches made before anything is merged, so that they are behind main later.
start behind
put AGENTS.md "rule change"
commit "rules" > /dev/null
push behind
start conflict
put PROJECT_STATUS.md "status from the conflict branch"
commit "status" > /dev/null
push conflict

echo "1. documents-only branch, no run"
start docs
put PROJECT_STATUS.md "status 1"
put reports/Development/SESSION_HANDOFF.md "handoff 1"
put reports/Development/new.md "decision"
put reports/shot.png "png"
git -C "$R" rm -q CLAUDE.md
docs=$(commit "docs")
push docs
before=$(main_of)
mt docs --dry-run
check "docs dry run succeeds" has "would merge docs ($docs) into main: documents only, no CI run"
check "docs dry run: main unchanged" same "$(main_of)" "$before"
mt docs
check "docs: merged" has "merge_tested: main = $(main_of) (documents only over $before, no CI run)"
check "docs: lists an added file" has "A reports/Development/new.md"
check "docs: lists a deleted file" has "D CLAUDE.md"
check "docs: no gh call" test ! -s "$GH_LOG"
check "docs: merge onto the old main" same "$(git -C "$O" rev-parse main^1)" "$before"
check "docs: merge of the branch head" same "$(git -C "$O" rev-parse main^2)" "$docs"
check "docs: main tree = branch tree" same "$(tree_of main)" "$(tree_of "$docs")"
mt docs 123
check "docs again: already in main, exit 0" has "is already in main; nothing to merge"

echo "2. documents-only branch behind main (three-way merge), and a conflicting one"
before=$(main_of)
mt behind
check "behind: merged without a run" has "documents only over $before"
check "behind: main has the rule change" same "$(git -C "$O" show main:AGENTS.md)" "rule change"
check "behind: main kept the earlier docs merge" same "$(git -C "$O" show main:PROJECT_STATUS.md)" "status 1"
before=$(main_of)
mt conflict
check "conflict: refused" test $? = 1
check "conflict: says so" has "conflicts; local main is back at origin/main, nothing pushed"
check "conflict: main unchanged" same "$(main_of)" "$before"
check "conflict: merge clone clean" same "$(git -C "$M" status --porcelain)" ""
check "conflict: local main = origin/main" same "$(git -C "$M" rev-parse main)" "$before"

echo "3. tested code, then documents only: the run is reused"
start reuse
put main.cpp "code 3"
tested=$(commit "code")
run_ok 301 success reuse "$tested"
put PROJECT_STATUS.md "status 3"
put reports/Test_Evidence/run301.log "log"
head=$(commit "status after CI")
push reuse
before=$(main_of)
mt reuse 301 --dry-run
check "reuse dry run with the run id" has "would merge reuse ($head, run 301 tested $tested) into main"
check "reuse dry run: main unchanged" same "$(main_of)" "$before"
mt reuse
check "reuse without run id: run found" has "run 301 tested $tested; since then documents only:"
check "reuse: lists the documents" has "M PROJECT_STATUS.md"
check "reuse: merged" has "merge_tested: main = $(main_of) (tree of $head = run 301's $tested plus documents)"
check "reuse: main tree = branch head tree" same "$(tree_of main)" "$(tree_of "$head")"
check "reuse: looked up fork-build.yml runs of the branch" grep -q "run list --workflow fork-build.yml --branch reuse --status success" "$GH_LOG"
check "reuse: merge message names the run" grep -q "tested by run 301 at" <(git -C "$O" log -1 --format=%s main)

echo "4. tested code, main moves by documents only, branch merges main: still reused"
start moved
put main.cpp "code 4"
tested=$(commit "code")
run_ok 401 success moved "$tested"
push moved
start docs4
put PROJECT_STATUS.md "status 4"
commit "status" > /dev/null
push docs4
mt docs4
check "docs4 merged" has "documents only over"
before=$(main_of)
mt moved 401
check "moved without main: refused" has "origin/main is not in origin/moved"
check "moved without main: main unchanged" same "$(main_of)" "$before"
git -C "$R" switch -q moved && git -C "$R" fetch -q origin && git -C "$R" merge -q --no-edit origin/main
head=$(git -C "$R" rev-parse HEAD)
push moved
mt moved 401
check "moved with main merged: run 401 reused" has "(tree of $head = run 401's $tested plus documents)"

echo "5. code changed after the tested commit: refused"
start after
put main.cpp "code 5"
tested=$(commit "code")
run_ok 501 success after "$tested"
put main.cpp "code 5 again"
commit "more code" > /dev/null
push after
before=$(main_of)
mt after 501
check "after, run given: refused" has "changed more than documents since run 501"
check "after, run given: names the file" has "M main.cpp (not on the document list)"
mt after
check "after, no run: refused" has "no successful fork-build.yml run on after"
check "after: main unchanged" same "$(main_of)" "$before"

echo "6. code changed, no run: refused"
start norun
put CMakeLists.txt "build change"
commit "build" > /dev/null
push norun
mt norun
check "no run: refused" test $? = 1
check "no run: CI needed" has "CI needed, 1 changed files are not plain documents"
check "no run: tells how to run CI" has "gh workflow run fork-build.yml --ref norun"
check "no run: main unchanged" same "$(main_of)" "$before"

echo "7. files that are not on the document list need CI"
offlist() {   # offlist <branch> <expected text>: the branch alone, no run, must be refused naming the file
    push "$1"
    mt "$1"
    check "$1: refused" has "no successful fork-build.yml run on $1"
    check "$1: $2" has "$2"
    check "$1: main unchanged" same "$(main_of)" "$before"
}
start helpfile && put help/x.md "help change" && commit "help" > /dev/null
offlist helpfile "M help/x.md (not on the document list)"
start qrc && put icons.qrc "qrc change" && commit "qrc" > /dev/null
offlist qrc "M icons.qrc (not on the document list)"
start design && put docs/design.md "design change" && commit "design" > /dev/null
offlist design "M docs/design.md (not on the document list)"
start reportcode && put reports/D0_tests/test.cpp "code in reports" && commit "report code" > /dev/null
offlist reportcode "M reports/D0_tests/test.cpp (not on the document list)"
start modechange && chmod +x "$R/PROJECT_STATUS.md" && git -C "$R" update-index --chmod=+x PROJECT_STATUS.md &&
    commit "mode" > /dev/null
offlist modechange "M PROJECT_STATUS.md (mode 100644 -> 100755)"
start rename && git -C "$R" mv main.cpp reports/main.md && commit "rename" > /dev/null
offlist rename "D main.cpp (not on the document list)"
start qrcafter
put main.cpp "code 7"
tested=$(commit "code")
run_ok 701 success qrcafter "$tested"
put icons.qrc "qrc after CI"
commit "qrc after CI" > /dev/null
push qrcafter
mt qrcafter 701
check "qrc after the tested commit: refused" has "changed more than documents since run 701"
check "qrc after the tested commit: names it" has "M icons.qrc (not on the document list)"

echo "8. run checks kept from before"
start exact
put main.cpp "code 8"
head=$(commit "code")
push exact
run_ok 801 failure exact "$head"
mt exact 801
check "failed run: refused" has "run 801 is 'failure', not success"
mt exact
check "failed run only: no run found" has "no successful fork-build.yml run on exact"
mt exact 701
check "run of another branch: refused" has "run 701 ran on 'qrcafter', not 'exact'"
run_ok 802 success exact "$head"
git -C "$M" switch -q main && git -C "$M" commit -q --allow-empty -m "stray local commit"
mt exact 802
check "local main ahead of origin/main: refused" has "local main has commits that are not on origin/main"
git -C "$M" reset -q --hard origin/main
before=$(main_of)
mt exact 802
check "exact run: merged as before" has "merge_tested: main = $(main_of) (tree of $head, run 802)"
check "exact run: merge message as before" same "$(git -C "$O" log -1 --format=%s main)" "Merge exact (tested by run 802)"
check "exact run: main tree = tested tree" same "$(tree_of main)" "$(tree_of "$head")"
check "exact run: first parent is the old main" same "$(git -C "$O" rev-parse main^1)" "$before"

echo "merge_tested selftest: $pass passed, $fail failed"
[ "$fail" = 0 ]
