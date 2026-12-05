# Releasing

1. Bump `VERSION` in `Makefile`, commit, tag: `git tag v0.1.0`.
2. Push the repo and the tag to `github.com/tackleit-app/powerbar`.
3. `make dist VERSION=0.1.0` → `build/powerbar-0.1.0.tar.gz` and its SHA-256.
4. Create a GitHub release for the tag and attach the tarball:
   `gh release create v0.1.0 build/powerbar-0.1.0.tar.gz --title v0.1.0 --notes "..."`
5. In `github.com/tackleit-app/homebrew-tap`, update `Formula/powerbar.rb` (`url`, `sha256`),
   commit and push.
6. Check: `brew update && brew upgrade powerbar` (or `brew install tackleit-app/tap/powerbar`),
   then `brew test powerbar && brew audit --strict tackleit-app/tap/powerbar`.
