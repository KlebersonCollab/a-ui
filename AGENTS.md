# A-UI Guidelines

## Releases & Tags
- The GitHub Actions workflow (`.github/workflows/release.yml`) builds Linux, Windows (with bundled CPython embeddable), and macOS artifacts on `v*` tags or manual `workflow_dispatch`.
- After any `git push` that changes the app and needs a rebuild/release, **always ask the user if they want to create and push a new `v*` tag** (e.g., `git tag v0.1.1 && git push --tags`) to trigger the release workflow.
