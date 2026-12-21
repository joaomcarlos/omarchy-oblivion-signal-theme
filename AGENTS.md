# Repository workflow

- Finish every requested code change with a clean, reviewable commit and push it to the current branch's configured upstream. Do not leave completed work only in the working tree. If the task cannot be completed, or commit/push is blocked, report the exact blocker and the remaining state.
- Before committing, inspect `git status` and the full diff. Commit only changes for the requested feature or fix; split unrelated work into separate commits and preserve pre-existing user changes. Never use blanket staging when unrelated changes are present.
- Verify the result in its target environment when available before claiming it works. Commit and push before installing, flashing, or otherwise changing a live device.
- Do not add agent or tool attribution to commits, source, docs, or artifacts.
