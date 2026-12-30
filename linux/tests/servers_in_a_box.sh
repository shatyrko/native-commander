#!/bin/sh
# servers_in_a_box.sh PROGRAM [TEST]: runs the test of the servers with the real GVfs, but apart from everything of
# the person: no files of the home folder, no session, no keyring, no network. The server is a program on this
# computer. Needs bubblewrap, gvfs and the sftp-server of OpenSSH.
set -e
if [ -z "$NC_IN_THE_BOX" ]; then
    program=$(realpath "$1")
    exec bwrap --ro-bind / / --dev /dev --dev-bind /dev/fuse /dev/fuse --proc /proc \
        --tmpfs /home --tmpfs /root --tmpfs /run --tmpfs /tmp \
        --ro-bind "$(realpath "$0")" /tmp/box.sh --ro-bind "$program" /tmp/program \
        --unshare-user --uid 0 --gid 0 --unshare-net --unshare-pid --unshare-ipc --cap-add ALL \
        --die-with-parent --clearenv --setenv PATH /usr/bin --setenv NC_IN_THE_BOX 1 --setenv NC_ONLY "$2" \
        dbus-run-session -- sh /tmp/box.sh
fi

export HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/run NC_TEST_SERVED=/tmp/served
export NC_TEST_SERVER="sftp://box$NC_TEST_SERVED"
mkdir -p $HOME $XDG_RUNTIME_DIR/gvfs $NC_TEST_SERVED /tmp/bin
chmod 700 $XDG_RUNTIME_DIR
for server in /usr/lib/ssh/sftp-server /usr/lib/openssh/sftp-server /usr/libexec/openssh/sftp-server; do
    if [ -x $server ]; then break; fi
done
# Stands in for ssh.
cat >/tmp/bin/ssh <<END
#!/bin/sh
if [ "\$1" = -V ]; then echo "OpenSSH_9.9p1" >&2; exit; fi
exec $server
END
chmod +x /tmp/bin/ssh
export PATH=/tmp/bin:$PATH
for lib in /usr/lib /usr/libexec /usr/lib/gvfs; do
    if [ -x $lib/gvfsd ]; then break; fi
done
$lib/gvfsd &
sleep 1
$lib/gvfsd-fuse $XDG_RUNTIME_DIR/gvfs -f &
sleep 1
QT_QPA_PLATFORM=offscreen /tmp/program $NC_ONLY
