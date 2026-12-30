# The terminal

Below the panes is a real terminal: a shell, and every program that a terminal can run. The code is in
`core/src/terminal`, and the contract with the windows in `ffi/include/native_commander_terminal.h`.

## Who does what

What the bytes of a program mean is known by `alacritty_terminal`, the library of the terminal Alacritty
(Apache-2.0). The core adds what both windows need in the same way: which bytes belong to a key or a click,
colours, selecting, searching, what runs, and in which folder.

A thread reads what the programs write. When there is something new it makes a file descriptor readable, and
the window asks for the screen when it wants to draw. So a program can write as much as it likes, and the
window never draws more than one screen for each picture of the monitor. Printing 15 MB takes a little more than
half a second on a laptop, and the thread of the window works for about 20 ms of it.

The window compares the new screen with the last one and draws only the lines that differ. Frames, bars and
blocks (`│`, `█`, `▒`) are drawn as shapes and not as letters, because the letters of most fonts do not touch.

## The folder

Nothing has to be set up in the shell. The system says which program has the keys and in which folder it is.

- **To the terminal**: "Go to This Folder in the Terminal" writes a `cd` command with the path in quotes. If
  something else than the shell runs, nothing is written, because that program would get the text.
- **To the pane**: "Show the Terminal's Folder in the Pane".
- **Paths** can be written into the command line with a key or by dropping files. Each path arrives as one word.
  A name with control characters, for example a line break, is refused: a shell could take it for a command.

## The keys

Everything that is not in this list belongs to the program in the terminal, also `F5` and `Tab`.

| Linux | macOS | What |
| --- | --- | --- |
| ``Ctrl+` `` | ``Ctrl+` `` | Show the terminal and give it the keys; hide it if it has them |
| `Ctrl+Shift+J` | `Ctrl+Cmd+J` | From the files to the terminal and back |
| `Ctrl+Shift+G` | `Ctrl+Cmd+G` | Go to the folder of the pane |
| `Ctrl+Shift+E` | `Ctrl+Cmd+E` | Show the folder of the terminal in the pane |
| `Ctrl+Alt+Enter` | `Option+Cmd+Return` | Write the paths of the chosen files into the command line |
| `Ctrl+Shift+M` | `Ctrl+Cmd+M` | Large, over the panes |
| `Ctrl+Shift+C`, `V`, `A` | `Cmd+C`, `V`, `A` | Copy, paste, select all |
| `Ctrl+Shift+F` | `Cmd+F`, then `Cmd+G`, `Shift+Cmd+G` | Search, next, previous |
| `Ctrl+Click` | `Cmd+Click` | Open an address, or show a file in the pane |
| `Ctrl+Shift+T`, `W` | `Cmd+T`, `W` | New tab, close tab |
| `Ctrl+PageUp`, `PageDown` | `Ctrl+Tab`, `Ctrl+Shift+Tab`, `Shift+Cmd+[`, `]` | Change the tab |
| `Shift+PageUp`, `PageDown`, `Home`, `End` | the same, also with `Cmd` | Scroll |
| `Ctrl+Shift+Up`, `Down` | `Cmd+Up`, `Down` | Scroll by a line |
|  | `Cmd++`, `-`, `0` | Size of the text |

The first six can be changed in Settings.

On Linux, other commands of the window with `Ctrl+Shift` work in the terminal too, because programs in a
terminal cannot tell these from `Ctrl` alone. On macOS, programs never get to know of `Cmd`, so most commands
of the window stay as they are. Those for the chosen files, such as `Cmd+Delete`, do nothing while the terminal
has the keys: nobody there means files that are chosen somewhere else. `Cmd+Left`, `Right`, `Delete` and `K`
go to the begin and the end of the command line, empty it, and clear the screen, and `Option` with an arrow goes
from word to word. `Option` with a letter writes the sign that it writes everywhere on the Mac; in Settings it
can be for the programs instead, as Emacs likes it.

## Links

With `Ctrl` held, or `Cmd` on macOS, what is under the pointer is underlined if it leads somewhere: an address, or a file or
folder that exists. Names are looked up in the folder of the program that runs, so `ls`, `git status` and the
messages of a compiler work, also with a line number behind the name (`main.rs:12:5`), with blanks in the name,
and when a long line is wrapped. A click opens an address in the browser and shows a file in the pane; it never
opens the file itself. The menu has both too, and there a file can also be opened with its application.

- Only `http`, `https`, `ftp` and `mailto` are addresses, and `file` if it means a file on this computer. A program can write any text over a link that it
  marks itself, so the true address is shown beside the pointer.
- While `ssh`, `mosh` or `telnet` runs, only addresses are links: the names are those of another computer.
- The disk is asked on a thread of its own. A network folder that does not answer holds nothing up.

## What programs may not do

- Read the clipboard. They may write to it, up to 8 MB, which is how `vim` on another computer copies.
- Pretend that pasted text was typed. A shell that knows the difference (bash, zsh and fish do) does not run
  pasted lines before `Enter` is pressed.
- Be ended by accident. Closing a tab or the window while something runs asks first.
