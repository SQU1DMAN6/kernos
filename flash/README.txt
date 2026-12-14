Kernos runtime files are ready in RAM:/.

Try run something in RAM:/apps. Just pass the path of the executable in, or the
executable name (with or without the .elf suffix). These executables are already
in $PATH.

Try running `scallop` to start up the GUI. You won't regret it.

Also take a peek inside RAM:/system/iso/ if you want to bootstrap kernos.
There lies a simple GRUB configuration and the kernel binary.
That's basically everything you need to boot Kernos.

You may want to copy them into an existing FAT32 disk partition, along with
.path.env if you want to start a bootstrapping process.

Have fun and feel free.

Kernos, written by Quan Thai
