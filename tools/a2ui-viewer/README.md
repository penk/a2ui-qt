# a2ui-viewer

A gallery for A2UI surfaces. It shows upstream's examples, steps through their
messages, and displays the data model, actions and errors.

| Option | |
|---|---|
| `--replay FILE` | open an example, a message array or a single message |
| `--examples DIR` | use another directory of examples |
| `--list` | print the examples |
| `--step N` | process N messages, then pause |
| `--ws URL` | connect to an agent over WebSocket |
| `--stdio` | talk to an agent over standard input and output |
| `--dump-catalog` | print the sample custom catalog |
| `--screenshot FILE` | save a picture of the window and exit |
| `--dark`, `--light` | override the system appearance |
| `--size WxH` | window size, 1280x800 by default |

With `--screenshot` the exit code is 1 if there were errors or QML warnings.

Remote images are disabled.
