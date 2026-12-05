# Sending a useful report

Never share game files, keys, decrypted EBOOTs or converted packs. Logs and captures contain none of those.

## The phone log

1. On the game's page in the CellNative app, turn **CPU profile** on (Performance). It adds the lines that
   say where time goes.
2. Play until the problem shows, then close the game.
3. On the game's page, tap **Share log** and attach the file to your issue.

Say what you saw and roughly when: "green tint from the main menu on", "sound stops after the intro".
`docs/performance.md` explains the performance lines if you want to read the log yourself.

## A graphics capture (wrong colours, missing objects, flashing)

1. With the wrong picture on screen, press **Back** and tap **Capture this picture for a bug report**.
2. Wait for the "Saved" message (up to half a minute; the game stutters while it writes).
3. Attach `CellNative/captures/<TITLE ID>-graphics.zip` from the phone's storage, together with the log.

The zip holds one frame taken apart: an image of every render target after each pass, `passes.txt` (the
state of each pass) and `draws.txt` (every draw). It needs a pack made by CellNative 0.6.28 or later.

## The converter log

If Convert fails on the PC, copy everything in the converter's log box (or attach
`%LOCALAPPDATA%\CellNative\work\<TITLE ID>\build.log`) and say at which step it stopped.

## What makes a report easy to act on

- The title ID, the CellNative version, the phone model.
- One problem per issue.
- If you changed anything under Troubleshooting > Extra settings, list it.
