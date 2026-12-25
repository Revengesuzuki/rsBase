<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Code signing</p>

# Code signing policy

rsBase is not signed. Windows may show "Windows protected your PC" on the first start (More info → Run anyway),
and the macOS builds carry a free ad-hoc signature only. The [README](README.md#install) describes the first start on
each system. Later Windows releases may be signed through the SignPath Foundation (free code signing provided by
SignPath.io, certificate by SignPath Foundation) if the project is accepted. The rest of this page says how that will
work.

## What gets signed

Only files built by the GitHub Actions release workflow of this repository, from a version tag (`v1.0.0` and so on):
`rsbase.exe` and the `rsengine-*.exe` builds in the Windows archive. Nothing built on a personal computer is signed.

## Roles

rsBase has one maintainer, who holds every role:

- **Author and reviewer:** writes or reviews every change before it is merged. Changes from other people come as pull
  requests and are read in full before merging.
- **Approver:** approves each signing request by hand in SignPath.

GitHub and SignPath accounts of the maintainer use multi-factor authentication.

## Privacy

rsBase has no telemetry. Once a day it asks GitHub for the newest version, which you can switch off in the settings.
Otherwise it goes online only for what you ask for: games from Lichess or Chess.com by user name, the
update of the titled players' games, the list of broadcasts in Live analysis and the one you follow, amateur games
for the opening tree, the Lichess puzzle file, the Syzygy tables, and the online tablebase when you turn it on (it sends the position on the board). See `SECURITY.md` for the list of addresses.

## Removing rsBase

The archives are not installers: delete the rsBase folder. The app's own data (settings, puzzles, repertoire) is in
`%APPDATA%\dev.rsengine.rsbase` on Windows, `~/Library/Application Support/dev.rsengine.rsbase` on macOS and
`~/.local/share/dev.rsengine.rsbase` on Linux; delete that folder too to remove everything.
