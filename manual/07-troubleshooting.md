# Troubleshooting

## "Bare Metal A1200" is not in trapdoor's menu

The stick needs `trapdoor\apps\baremetal1200\app.txt` and `bin\Emu68.img`. Unzip the download onto the top of the
stick, not into a folder of its own.

## Its menu opens instead of the Amiga

No default configuration, or the one named cannot start. Choose a configuration and press Start; the message says what is
missing. A Kickstart is needed to start one, not to save it.

## Nothing can be saved

"The stick was not ejected": put it in a PC and check the drive (`chkdsk X: /f`, with its letter), then eject it safely.

## The stick or an adapter is not seen after a restart

Pull it out and put it back, or unplug the machine and start again.

## A button is greyed out

Read its message. Most need the stick present and read.

## Closing Settings without saving

Closing without OK/Save discards the changes; that is deliberate.

## Getting back to the machine's own system

Tap the power button to leave BareMetal1200, and pick The A1200 in trapdoor's menu.
