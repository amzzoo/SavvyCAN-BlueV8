#!/usr/bin/env bash
# Issue #4 7522363555 item 8: merge a branch into main only when the merged tree is exactly the
# tree a successful Windows CI run tested. Run from a clean worktree of this repository.
#
#   scripts/merge_tested.sh <branch> <run-id> [--dry-run]
#
# Refuses unless: the run succeeded, ran on <branch>, tested the branch's current remote head, and
# that head already contains origin/main (merge main into the branch and run CI again otherwise).
# Then main gets a normal merge commit (--no-ff), the script checks that its tree equals the tested
# head's tree, and pushes main alone (never force). Prints the merge commit.
set -euo pipefail

branch=${1:?usage: merge_tested.sh <branch> <run-id> [--dry-run]}
run=${2:?usage: merge_tested.sh <branch> <run-id> [--dry-run]}
dry=${3:-}

die() { echo "merge_tested: $*" >&2; exit 1; }

[ -z "$(git status --porcelain --untracked-files=no)" ] || die "worktree has uncommitted changes"
git fetch -q origin main "$branch"

read -r conclusion head_branch head_sha < <(gh run view "$run" --json conclusion,headBranch,headSha \
    --jq '[.conclusion, .headBranch, .headSha] | join(" ")')
[ "$conclusion" = success ] || die "run $run is '$conclusion', not success"
[ "$head_branch" = "$branch" ] || die "run $run ran on '$head_branch', not '$branch'"
remote_head=$(git rev-parse "origin/$branch")
[ "$head_sha" = "$remote_head" ] || die "run $run tested $head_sha but origin/$branch is $remote_head: run CI on the head"
git merge-base --is-ancestor origin/main "$head_sha" ||
    die "origin/main is not in $head_sha: merge main into $branch, push, run CI again"

if [ "$dry" = --dry-run ]; then
    echo "merge_tested: would merge $branch ($head_sha, run $run) into main"
    exit 0
fi

git switch -q main
git merge -q --ff-only origin/main
git merge -q --no-ff --no-edit "origin/$branch" -m "Merge $branch (tested by run $run)"
git diff --quiet "$head_sha" HEAD || die "merged tree differs from the tested tree $head_sha; main not pushed (reset local main to origin/main)"
git push -q origin main
merged=$(git rev-parse HEAD)
[ "$(git ls-remote origin refs/heads/main | cut -f1)" = "$merged" ] || die "origin/main is not $merged after push"
echo "merge_tested: main = $merged (tree of $head_sha, run $run)"
