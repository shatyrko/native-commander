# Servers

The program does not speak SFTP or SMB itself. The system connects a server and shows it as a folder, and
everything else works as on a disk: panes, copying with a plan, search, archives, the terminal.

On Linux the system is GVfs, and the way to it is GIO ([servers.cpp](../linux/src/servers.cpp)). So the keys and
the settings in `~/.ssh` count, a server that another program has connected is there too, and the passwords are
in the keyring. The program never writes a password anywhere: if somebody types one into an address, it is left
out, and asked for when the server wants it.

## Rules

- **An unknown server is a question.** No key answers it by accident: both answers have to be chosen. If a
  server shows another key than the last time, it is not connected at all.
- **Connecting never stops the window.** Each connection has its own thread. The `X` in Places ends the wait.
- **Each server counts as a disk of its own**, although GVfs shows all of them in one folder. A move from one to
  another is therefore a copy that is checked before the original goes, and each has its own queue of jobs.
- **There is no trash on a server.** Deleting asks at once, and says so.
- **Nothing large is fetched without a wish**: folders are not counted, and files over 12 MB have no small
  picture until somebody opens them.
- **A server has a name**, and a path on it reads `attic:/films`. Every field for a path understands that. Two
  servers never have the same name.

## Links

GVfs shows a link to a folder as if it were that folder. Whoever deletes such a "folder" with everything in it
deletes what the link leads to. So the core asks the front end about every folder on such a file system
(`nc_links_tell_with` in [native_commander.h](../ffi/include/native_commander.h)), and GIO knows the truth. If
nobody can tell, the core does not go into the folder, neither to delete nor to copy nor to search.

## Tests

`servers` in ctest uses servers that are only folders. The real GVfs is tried apart from the person's files,
session and keyring, in a box without a network:

```
cmake --build linux/build --target servers-real
linux/tests/servers_in_a_box.sh linux/build/servers-real
```

Not tried yet: Windows shares, WebDAV and FTP with a real server.

## macOS

Here the system is NetFS ([Servers.swift](../macos/Sources/NativeCommander/Servers.swift)), the same as behind
"Connect to Server" in the Finder. macOS asks for the name, the password and the shared folder in its own windows,
keeps the password in the keychain, and shows the server as a disk. So the program sees no password at all.

It connects Windows shares, WebDAV, NFS and AFP, and can only read from FTP. It has nothing for SFTP: such an address
is refused with a reason. A server that is kept in the sidebar and a disk that is there are recognized as the same by
the address with which macOS would connect the disk again.

The tests have a stand-in for NetFS and connect nothing.
