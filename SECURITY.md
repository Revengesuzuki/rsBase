<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Security</p>

# Security

## Reporting a problem

Please report security problems privately through GitHub's "Report a vulnerability" button on the Security tab of
this repository, not in a public issue. Include the rsBase version (Settings → Your data), the operating system, and
the file or steps that trigger the problem. A crafted PGN, ChessBase, `.ctg`, `.rspz` or
`.rsnnue` file that crashes the app or the engine counts.

You get an answer within a week. A fix goes into the next release and is named in `CHANGELOG.md` once it is out.

## Supported versions

Only the latest release gets fixes.

## What rsBase does and does not do

- No telemetry and no accounts. Nothing about you leaves the computer unless you start a download, open Live analysis (it
  loads the list of broadcasts) or turn on the online tablebase (it sends the position).
- Once a day rsBase asks GitHub for the newest release (`api.github.com`). You can switch that off under Settings → Your
  data; the button "Check for updates" stays. GitHub sees your IP address and the version of rsBase, as with any
  download. A new version is then downloaded (`github.com`) and installed when you close rsBase. With the second switch
  there off, that happens only after you click *Update*.
- An update is used only if its size, the SHA-256 in the release's list and the SHA-256 that GitHub itself gives all
  agree, and if the new program starts. The files are not signed: whoever could change the release on GitHub could also
  change these sums. The old version stays until the new one is complete, and comes back if the step breaks off.
- The network is used only for: game downloads by user name (`lichess.org`, `api.chess.com`); a game or study whose
  Lichess link you paste (`lichess.org`); the list of
  official tournament broadcasts in Live analysis and the one you follow (`lichess.org`); the update of the titled
  players' games (`lichess.org`, `database.lichess.org`); amateur games for the opening tree
  when you choose to download them (`database.lichess.org`); the Lichess puzzle file when you choose to download it
  (`database.lichess.org`); the Syzygy tables when you choose to download them (`tablebase.lichess.ovh`, every file
  checked against a SHA-256 list inside the program); the updates of rsBase (`api.github.com`, `github.com`); the online
  tablebase when you turn it on (`tablebase.lichess.ovh`). The app builds every address itself and checks user
  names and ids first.
- The engine itself uses the network only when you type its commands for training data, `datasets` and `ingest`
  (`database.lichess.org`, `www.pgnmentor.com`). The app never sends them.
- Downloads run through the operating system's `curl` with https only (also on redirects), size and time limits, and
  no shell. On Windows the app starts `%SystemRoot%\System32\curl.exe` by its full path.
- Other programs that rsBase starts: the engines you chose, the system's `tar` (or `hdiutil` on the Mac) to unpack an
  update, and the system's own way to open a page for printing or the download page. Programs and libraries in the folder
  of a file you open are not used.
- Games, comments and names are only ever drawn as text. Printing writes one self-contained HTML page with every text
  escaped and a `default-src 'none'` content security policy.
- The engine runs as a separate process with no window. A command to it, saved engine options included, is refused
  if it contains a line break, so one setting cannot smuggle in a second command.
- Opening a database never changes it. rsBase writes in these places:
  - its data folder, which *Settings → Your data* shows and can move: `%APPDATA%\dev.rsengine.rsbase` on Windows,
    `~/Library/Application Support/dev.rsengine.rsbase` on the Mac and `~/.local/share/dev.rsengine.rsbase` on Linux.
    Games from ChessBase, Scid and packed files are put there as PGN, in `imported`;
  - a PGN file, when you save or add games. Next to it there are then the folder `rsBase backups` and, during the work,
    files that end in `.rsdb-tmp`, `.rsdb-append` or `.tmp`;
  - the files you name when you export;
  - the system's temporary folder: pages for printing in `rsBase print`, and a small `rsBase-….lock` for every PGN file
    that was written to;
  - its own program folder, for an update.
- To remove rsBase, delete its program folder (on Linux run `add-to-menu.sh --remove` first) and, if you do not want to
  keep your games and settings, the data folder.
- Error logs stay on the computer and shorten file paths to the file name.

## Building it yourself

The release archives are built by GitHub Actions from the tagged source. `SHA256SUMS-app.txt` and
`SHA256SUMS-engine.txt` in each release list the hash of every archive. From 3.0.1 on `SHA256SUMS-contents.txt` lists
every file inside the eight packages of the app.
