#!/usr/bin/env bash
# Issue #4 7522363555 item 8, issue #16 item 2: merge a branch into main only when everything main gets,
# apart from the status/rule/handoff documents of is_doc below, is what a successful Windows CI run
# (fork-build.yml) tested. Run from a clean clone of this repository. Usage and the document list: scripts/README.md.
#
#   scripts/merge_tested.sh <branch> [<run-id>] [--dry-run]
#
# The actual file differences decide (no "[skip ci]" or other hand-written marks):
# - Documents only: compared with main, the branch changes only files on the document list. No CI run needed
#   (a run id given is not used). The files are listed; anything else, a mode change, a symlink or a submodule
#   means CI is needed; a merge conflict is refused; the merged main is checked again before the push.
# - Anything else needs a successful fork-build.yml run on <branch> for a commit T of the branch, and the branch
#   head may differ from T only in documents (T = head: the run tested the head itself). Without <run-id> the
#   newest such run is looked up. origin/main must already be in the branch head (merge main into the branch
#   otherwise); main then gets exactly the head's tree.
# Then main gets a normal merge commit (--no-ff), the merged tree is checked, and main alone is pushed (never
# force). Prints the merge commit.
set -euo pipefail

usage="usage: merge_tested.sh <branch> [<run-id>] [--dry-run]"
die() { echo "merge_tested: $*" >&2; exit 1; }

branch=${1:?$usage}
shift
run= dry=
for a in "$@"; do
    case $a in
        --dry-run) dry=1 ;;
        '' | *[!0-9]*) die "$usage ('$a' is not a run id)" ;;
        *) [ -z "$run" ] || die "$usage (two run ids)"; run=$a ;;
    esac
done

# The documents that need no CI. Checked 2026-12-10 (issue #16): nothing in the build (CMakeLists.txt,
# unit_tests/**/CMakeLists.txt, SavvyCAN.pro, test/test.pro, icons.qrc, images.qrc), the packages and the
# installer (fork-build.yml, tools/ci/run_d2_windows.ps1, tools/ci/bluev8-setup.nsi) or the CI checks reads them.
# reports/ only for these record and image types: CI's tools/ci/check_macro_directives.py scans every tracked
# C/C++ file, reports/D0_tests/test.cpp included. help/, docs/, README.md, LICENSE*, THIRD_PARTY_NOTICES.md,
# scripts/ and everything else need CI (help/ and the licence files are packaged).
is_doc() {
    case $1 in
        PROJECT_STATUS.md | AGENTS.md | CLAUDE.md | PROJECT_REQUIREMENTS.md | BLUEV8_CHANGELOG.md) return 0 ;;
        reports/*.md | reports/*.txt | reports/*.log | reports/*.json | reports/*.jsonl) return 0 ;;
        reports/*.xml | reports/*.csv | reports/*.png | reports/*.jpg | reports/*.jpeg) return 0 ;;
    esac
    return 1
}

tmp=$(mktemp "${TMPDIR:-/tmp}/merge_tested.XXXXXX")
trap 'rm -f "$tmp"' EXIT

# docs_diff <from> <to>: every changed file goes into $listing ("  <status> <path>" lines), the ones that
# are not plain documents (off the list, or not a regular non-executable file on both sides) also into $off.
# Returns 0 when $off is empty. Renames count as a deletion plus an addition. Plumbing diff-tree: no diff.* settings
# (ignoreSubmodules, relative, renames) of the user can hide a change.
docs_diff() {
    local meta path om nm ob nb st
    listing= off=
    git diff-tree -r -z --no-renames "$1" "$2" > "$tmp" || die "git diff-tree $1 $2 failed"
    while IFS= read -r -d '' meta && IFS= read -r -d '' path; do
        read -r om nm ob nb st <<< "$meta"
        om=${om#:}
        listing="$listing  $st $path"$'\n'
        case "$om $nm" in
            "100644 100644" | "000000 100644" | "100644 000000")
                is_doc "$path" || off="$off  $st $path (not on the document list)"$'\n' ;;
            *) off="$off  $st $path (mode $om -> $nm)"$'\n' ;;
        esac
    done < "$tmp"
    [ -z "$off" ]
}

# covers <sha>: the branch head is <sha>, or contains it and differs from it only in documents.
# Returns 2 when <sha> is not in the branch head, 1 when more than documents changed since.
covers() {
    listing= off=
    git cat-file -e "$1^{commit}" 2> /dev/null && git merge-base --is-ancestor "$1" "$head" || return 2
    [ "$1" = "$head" ] || docs_diff "$1" "$head"
}

[ -z "$(git status --porcelain --untracked-files=no)" ] || die "worktree has uncommitted changes"
git fetch -q origin main "$branch"
main_sha=$(git rev-parse --verify "origin/main^{commit}")
head=$(git rev-parse --verify "origin/$branch^{commit}")

if git merge-base --is-ancestor "$head" "$main_sha"; then
    echo "merge_tested: origin/$branch ($head) is already in main; nothing to merge"
    exit 0
fi

base=$(git merge-base "$main_sha" "$head") || die "origin/$branch has no history in common with origin/main"
if docs_diff "$base" "$head"; then
    mode=docs
    echo "merge_tested: documents only, no CI run needed${run:+ (run $run not used)}:"
    printf '%s' "$listing"
    msg="Merge $branch (documents only, no CI run needed)"
else
    echo "merge_tested: CI needed, $(printf '%s' "$off" | grep -c .) changed files are not plain documents; first:$(printf '%s' "$off" | head -n 1)"
    git merge-base --is-ancestor "$main_sha" "$head" ||
        die "origin/main is not in origin/$branch: merge main into $branch, push, then run this again (it says whether CI must run again)"
    if [ -n "$run" ]; then
        info=$(gh run view "$run" --json headBranch,headSha,conclusion \
            --jq '"\(.headBranch) \(.headSha) \(.conclusion)"') || die "gh run view $run failed"
        read -r run_branch tested conclusion <<< "$info"
        [ "$conclusion" = success ] || die "run $run is '$conclusion', not success"
        [ "$run_branch" = "$branch" ] || die "run $run ran on '$run_branch', not '$branch'"
        if covers "$tested"; then :; else
            [ $? = 2 ] && die "run $run tested $tested, which is not in origin/$branch ($head)"
            printf '%s' "$off" >&2
            die "origin/$branch ($head) changed more than documents since run $run tested $tested: run CI on the head"
        fi
    else
        runs=$(gh run list --workflow fork-build.yml --branch "$branch" --status success --limit 100 \
            --json databaseId,headBranch,headSha,conclusion \
            --jq '.[] | "\(.databaseId) \(.headBranch) \(.headSha) \(.conclusion)"') || die "gh run list failed"
        while read -r id run_branch tested conclusion; do
            [ -n "$id" ] && [ "$conclusion" = success ] && [ "$run_branch" = "$branch" ] || continue
            if covers "$tested"; then run=$id; break; fi
        done <<< "$runs"
        [ -n "$run" ] || die "no successful fork-build.yml run on $branch tested its head or a commit the head differs from only in documents: gh workflow run fork-build.yml --ref $branch, then merge_tested.sh $branch <run-id>"
    fi
    if [ "$tested" = "$head" ]; then
        mode=exact
        msg="Merge $branch (tested by run $run)"
    else
        mode=reuse
        echo "merge_tested: run $run tested $tested; since then documents only:"
        printf '%s' "$listing"
        msg="Merge $branch (tested by run $run at ${tested:0:7}; documents only since)"
    fi
fi

if [ -n "$dry" ]; then
    case $mode in
        docs) echo "merge_tested: would merge $branch ($head) into main: documents only, no CI run" ;;
        exact) echo "merge_tested: would merge $branch ($head, run $run) into main" ;;
        reuse) echo "merge_tested: would merge $branch ($head, run $run tested $tested) into main" ;;
    esac
    exit 0
fi

git switch -q main
git merge -q --ff-only origin/main
[ "$(git rev-parse HEAD)" = "$main_sha" ] || die "local main has commits that are not on origin/main; nothing merged (reset local main to origin/main)"
if ! git merge -q --no-ff --no-edit "origin/$branch" -m "$msg"; then
    git merge --abort || true
    die "merging $branch into main conflicts; local main is back at origin/main, nothing pushed: merge main into $branch, resolve, push, run this again"
fi
if [ $mode = docs ]; then
    docs_diff "$main_sha" HEAD || die "merged main differs from origin/main in more than documents; main not pushed (reset local main to origin/main)"
else
    [ "$(git rev-parse "HEAD^{tree}")" = "$(git rev-parse "$head^{tree}")" ] ||
        die "merged tree differs from origin/$branch ($head); main not pushed (reset local main to origin/main)"
fi
git push -q origin main
merged=$(git rev-parse HEAD)
[ "$(git ls-remote origin refs/heads/main | cut -f1)" = "$merged" ] || die "origin/main is not $merged after push"
case $mode in
    docs) echo "merge_tested: main = $merged (documents only over $main_sha, no CI run)" ;;
    exact) echo "merge_tested: main = $merged (tree of $head, run $run)" ;;
    reuse) echo "merge_tested: main = $merged (tree of $head = run $run's $tested plus documents)" ;;
esac
