# macOS popup invisible after sleep/wake: evidence

macOS 26.7 VM (Testbed `macos-vm`, Intel, no GPU so Qt Quick runs on OpenGL), Qt 6.11.3, Speecher source build with E2E hooks, stub provider, TextEdit as the target.

- `01-baseline-popup.png`: master, normal dictation, popup visible.
- `02-master-stale-screen-popup-missing.png`: master after Qt is left holding a screen whose display is gone. Speecher is listening (mic indicator in the menu bar), the previous dictation was pasted into TextEdit, and no popup is drawn. `master-stale-screen.log.txt` shows the dictation completing (`deliverFinal length= 60`) while Qt logs `Display requested for non-online display ... Deferring to next runloop pass` (1183 times in the full log; thinned here).
- `03-fix-stale-screen-popup-shown.png`: this branch, same state, popup drawn.
- `fix-cycles.log.txt`: this branch, five cycles of `pmset sleepnow` + display wake + gone display + dictation: each shows `rereading the displays`, Qt adding the live display and removing the offline one, and the dictation delivered; no `non-online display` line.
- `04-fix-fullscreen-space.png`: this branch, popup over a full-screen TextEdit on its own Space.
- `probe.m`, `qtprobe.mm`: the test-only libraries injected with `DYLD_INSERT_LIBRARIES`. `probe.m` logs the popup NSPanel's AppKit state; `qtprobe.mm`'s `stale` command overwrites the QCocoaScreen's display ID with an offline one, which is the state a missed wake leaves Qt in. They are not part of the PR.
