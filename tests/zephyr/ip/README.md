# Zephyr IP Tests

Tests of the socket server on Zephyr: requests and responses over TCP, and reports
broadcast over UDP.

They need no network. The server is on an interface that the tests define
(`src/test_network.c`), with an address of its own and nothing at the other end. What
is sent to the interface's own address never leaves the network stack, which is how the
clients of the tests reach the server; what the server broadcasts is kept by the
interface for the tests to look at, since a node does not hear its own broadcasts.

## User mode

With `userspace.conf` the tests and the threads of the server run in user mode
(`CONFIG_USERSPACE`), on targets that have one. The native targets do not.

```
west build -b qemu_x86 -- -DEXTRA_CONF_FILE=userspace.conf
```

The emulated machines catch less than a microcontroller with a memory protection unit
does: there, a user thread that reaches into the stack of another is stopped.

## What is not covered

- A subscription to reports over IP, which would take a second node to send them.
- Messages longer than one TCP segment (1460 bytes on Ethernet). Neither the server nor
  the client puts back together a message that arrives in pieces.
