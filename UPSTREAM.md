# Upstream changes

This fork follows two upstreams. The `/update-from-upstream` Claude Code skill reads and updates
this file; it's also readable by hand.

| Source | Remote | How we take changes |
|---|---|---|
| [ClassicOldSong/Apollo](https://github.com/ClassicOldSong/Apollo) `master` | `upstream` | `git merge` into `overhaul`. Our rewritten web UI wins conflicts; anything functional upstream adds to its UI gets ported into ours. |
| [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) `master` | `sunshine` | Reviewed commit by commit. Windows and shared fixes, security fixes and worthwhile features are cherry-picked (`-x`) or ported by hand. Linux/macOS-only, web UI, CI, docs and dependency bumps are skipped. |

`master` on our fork mirrors `upstream/master` (fast-forward only). Our work lives on `overhaul`.

## Where we are

<!-- The skill moves these markers forward after each review. Commits after a marker are unreviewed. -->
- Apollo: merged through `adc5c5a0` (2026-05-21, the last upstream commit as of 2026-12-17).
- Sunshine: reviewed through `1a96d135` (2025-09-26, Apollo's last merge of Sunshine). Nothing after
  it reviewed yet.
- Sunshine security advisories: reviewed through 2025-09-23 (`GHSA-6p7j-5v8v-w45h`), plus
  `GHSA-ph75-mgxh-mv57` (2026-05-21), which Apollo backported in `adc5c5a0`. Others published
  after 2025-09-23 are unreviewed.

## Log

Newest first. One section per review: what was taken (with our commit), what was skipped and why,
and anything waiting on a decision.
