# 14. Appendix

[日本語](../../manual/14-appendix.md) | English

## Limits

| Item | Limit |
|---|---|
| Heap | About 400 MB |
| Stack | 8 MB |
| Threads | 64 |
| Open files (including sockets) | 253 |
| Sockets | 32 (16 TCP connections, 8 UDP) |
| ssh connections | 3 (1 interactive shell) |
| Nested `system()` | 8 levels |

## What is missing

- `fork`, `exec`, `&`, shared libraries (`dlopen`)
- C++, `_Complex int`
- AF_UNIX SOCK_DGRAM, HTTP/3, ssh port forwarding
- HDMI, USB keyboards, Bluetooth, sound, GPIO interrupts

## Related documents

| Document | Contents |
|---|---|
| [Tutorial](../tutorial/README.md) | From your first C program to electronics |
| [Programming guide](../programming-guide.md) | Available functions, quirks, pitfalls |
| [GPU guide](../qpu.md) | The QPU and OpenMP target |
| [resume.md](../../resume.md), `CLAUDE.md` | Resuming development, history and records (Japanese) |

## License

Monocs is under the MIT license. What comes from other projects follows its own license ([list](../../../THIRD_PARTY.md); on the SD card, `/usr/share/licenses/`).
