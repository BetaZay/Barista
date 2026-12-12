#!/usr/bin/env bash
# Upload can finish before deploy-pages' single artifact lookup sees it.
# Retry only the read, never the deployment request.
set -euo pipefail
name=${1:?missing Pages artifact name}
id=${2:?missing uploaded artifact ID}
endpoint="repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/artifacts?name=$name"

for delay in 2 4 8 16; do
    sleep "$delay"
    if timeout 10s gh api "$endpoint" --jq '.artifacts[] | select(.expired == false) | "\(.name) \(.id)"' |
        grep -Fx "$name $id"; then
        exit 0
    fi
done
echo "Pages artifact $name ($id) did not become visible in run $GITHUB_RUN_ID" >&2
exit 1
