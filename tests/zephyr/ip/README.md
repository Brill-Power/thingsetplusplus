# Zephyr IP Tests

Tests of the socket server on Zephyr: requests and responses over TCP, and reports
broadcast over UDP.

They need no network. The server is on an interface that the tests define
(`src/test_network.c`), with an address of its own and nothing at the other end. What
is sent to the interface's own address never leaves the network stack, which is how the
clients of the tests reach the server; what the server broadcasts is kept by the
interface for the tests to look at, since a node does not receive its own broadcasts.

## User mode

With `userspace.conf` the tests and the threads of the server run in user mode
(`CONFIG_USERSPACE`), on targets that have one. The native targets do not.

```
west build -b qemu_x86 -- -DEXTRA_CONF_FILE=userspace.conf
```

`qemu_x86` catches less than a target with a memory protection unit does: there, a user
thread that reaches into the stack of another is stopped. An emulated Cortex-M55 has
one (`-p mps3/corstone300/an547`); see [docs/zephyr-user-mode.md](../../../docs/zephyr-user-mode.md).

## As the least important part of an application

With `load.conf` every thread of the tests, of the server and of the network stack is
preemptible and below priority 1, and a thread of the highest priority keeps the
processor to itself for 3 ms in every 10 ms. It can be combined with user mode:

```
west build -b <board> -- "-DEXTRA_CONF_FILE=userspace.conf;load.conf"
```

One cooperative priority is left in place, and a test checks that no thread has it:
the network stack of Zephyr 3.7 does not build with none, see `load.conf`.

## What is not covered

- A subscription to reports over IP, which would take a second node to send them.
- Messages longer than one TCP segment (1460 bytes on Ethernet). Neither the server nor
  the client puts back together a message that arrives in pieces.
