# 0. Before you start

[日本語](../../tutorial/00-start.md) | English

In this chapter you boot Monocs, connect to it from a PC and prepare a working folder.

## 0.1 What you need

- A Raspberry Pi Zero 2 W and a microSD card with Monocs written to it (how to make one: [chapter 2 of the manual](../manual/02-setup.md))
- A PC (Linux, Mac or Windows, with ssh)
- Power for the Zero 2 W (USB)

## 0.2 Connecting

USB is the easiest. Connect the Zero 2 W's port labelled "USB" (the inner one) to your PC: the board gets its power through it, and the PC sees it as a network device.

```sh
ssh monocs@192.168.7.2
```

To connect over Wi-Fi, first connect over USB and set up Wi-Fi and a password ([chapter 3 of the manual](../manual/03-connect.md)). `wifi status` shows Monocs's address, and the name `monocs.local` also works.

```sh
ssh monocs@monocs.local
```

Once connected, you see the prompt.

```
/root>
```

What you type here are commands for the Monocs shell. It works almost the same as bash on Linux (`ls`, `cd`, `cat`, `|`, `>` and so on).

## 0.3 A working folder

Keep your own files under `/root` (home). Copy the tutorial samples and work there.

```sh
cp -r /usr/share/samples/tutorial /root/tut
cd /root/tut
ls
```

## 0.4 Tools for writing files

There are two ways.

- **The editor `nano` on Monocs**: open a file with `nano hello.c`, save with Ctrl-O (confirm with Enter) and quit with Ctrl-X. The first time, you wait about 20 s while nano itself is compiled.
- **An editor on your PC**: with `sshfs` on the PC, you can open Monocs's files like a folder on the PC.

  ```sh
  mkdir -p ~/monocs
  sshfs monocs@monocs.local:/ ~/monocs
  # open the files in ~/monocs/root/tut/ in your usual editor
  ```

  Combined with `run -w` from chapter 1, the program runs again on Monocs every time you save on the PC.

## 0.5 Turning it off

Monocs writes files to the SD card about 1 s after you write them, in one batch. Unless you have just written something, you can unplug it at any time. To be sure, type `sync`, or stop it with `poweroff` before unplugging.

Next is [1. Your first C](01-hello.md).
