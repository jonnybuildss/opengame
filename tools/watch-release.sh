#!/bin/bash
# Follow the release of a tag until it is public. GitHub stops a job that has waited
# 15 minutes for a free machine, which happens often with Macs. Such jobs are started
# again; any other failure ends the script. Only the owner of the repository can
# restart a release, so run this on the owner's computer, logged in with gh.
set -euo pipefail

if [[ $# != 1 ]]; then
    echo 'Usage: watch-release.sh vX.Y.Z' >&2
    exit 2
fi
tag=$1
cd "$(dirname "$0")/.."

say() { echo "$(date +%H:%M) $*"; }
# {owner} and {repo} are filled in by gh.
api() { gh api "repos/{owner}/{repo}/$1" --jq "$2"; }

commit=$(api "commits/$tag" .sha)
run=$(gh run list --workflow Release --branch "$tag" --commit "$commit" --limit 1 \
    --json databaseId --jq '.[].databaseId')
last=
restarts=0
while :; do
    # Without an answer from GitHub, wait. Never restart a release that is already public.
    public=$(api 'releases?per_page=100' '.[] | select(.draft | not) | .tag_name') || { sleep 60; continue; }
    if grep -qxF "$tag" <<< "$public"; then
        say "$tag is public"
        exit 0
    elif [[ -z $run ]]; then
        echo "$tag has no release run" >&2
        exit 1
    fi
    state=$(api "actions/runs/$run" '"attempt \(.run_attempt): \(.status) \(.conclusion // "")"') || { sleep 60; continue; }
    [[ $state == "$last" ]] || say "$state"
    last=$state
    if [[ $state != *": completed "* ]]; then
        sleep 60
        continue
    fi

    jobs=$(api "actions/runs/$run/jobs?per_page=100" '.jobs[]
        | select(.conclusion != "success" and .conclusion != "skipped")
        | (if .conclusion == "cancelled" and (.runner_id // 0) == 0 then "no machine" else "failed" end) + ": " + .name') ||
        { sleep 60; continue; }
    now=$(api "commits/$tag" .sha) || { sleep 60; continue; }
    [[ -z $jobs ]] || echo "$jobs"
    if [[ $jobs != *"no machine: "* || $jobs == *"failed: "* ]]; then
        say "Not restarted: the release failed or was stopped" >&2
        exit 1
    elif [[ $now != "$commit" ]]; then
        say "Not restarted: $tag has moved to another commit" >&2
        exit 1
    elif [[ $((++restarts)) -gt 40 ]]; then
        say "Not restarted again after 40 times" >&2
        exit 1
    fi
    gh run rerun "$run" --failed
    sleep 60
done
