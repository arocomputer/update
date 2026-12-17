#!/bin/sh
# token.sh: check that RELEASE_TOKEN can do what a release needs here, without changing
# anything: GitHub accepts it, it may push (a dry-run push) and it may read pull requests.
# Runs in GitHub Actions, where the secret is: the token workflow, and each release before
# it tags.
set -eu
repo=${GITHUB_REPOSITORY:?run this in GitHub Actions}
fail() { printf 'RELEASE_TOKEN: %s\n' "$*" >&2; exit 1; }
[ -n "${RELEASE_TOKEN:-}" ] || fail "isn't set; run: gh secret set RELEASE_TOKEN --env Release --repo $repo"
case $RELEASE_TOKEN in
    github_pat_*) kind='a fine-grained token' ;;
    ghp_*) kind='a classic token' ;;
    *) kind="not a personal access token (they start github_pat_ or ghp_)" ;;
esac
printf 'RELEASE_TOKEN: %s, %s characters\n' "$kind" "${#RELEASE_TOKEN}"
case $RELEASE_TOKEN in *[[:space:]]*) fail 'contains a space or line break; paste it again' ;; esac
export GH_TOKEN="$RELEASE_TOKEN"
gh api "repos/$repo" --silent 2>/dev/null ||
    fail "GitHub doesn't accept it for $repo: a wrong, expired or revoked token, or one without $repo among its repositories"
git -c credential.helper= -c 'credential.helper=!gh auth git-credential' \
    push --dry-run --quiet "https://github.com/$repo" HEAD:refs/heads/release/token-check ||
    fail "can't push to $repo; give it Contents: Read and write"
gh api "repos/$repo/pulls?per_page=1" --silent 2>/dev/null ||
    fail "can't read pull requests in $repo; give it Pull requests: Read and write"
printf 'RELEASE_TOKEN: works for %s: it can push and read pull requests.\n' "$repo"
