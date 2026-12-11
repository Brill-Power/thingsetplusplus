# ThingSet++ in Zephyr user mode

With `CONFIG_USERSPACE`, the threads of an application can run unprivileged: they
reach only the memory and the kernel objects that they have been given. ThingSet++
can run that way in full: its own threads are user threads, and so is every thread
that handles a request or a report.

## What runs in user mode

| | |
|---|---|
| ThingSet over CAN: server, client, reports, subscriptions, control messages, address claim | yes |
| Socket server: requests over TCP, reports over UDP | yes |
| Persistence in EEPROM | yes |
| Properties, functions, groups, records, text mode | yes: plain code |
| Shell transport | **no**: the Zephyr shell runs in supervisor mode, and a request typed at it is handled in its thread. Leave `CONFIG_THINGSET_PLUS_PLUS_BACKEND_SHELL` off in an application that is to have no ThingSet code in supervisor mode. |

## What an application has to do

### 1. Put the data where user threads can reach it

The globals of ThingSet++ (the registry of nodes, ...) and the application's own
ThingSet objects go into a memory partition that is in the memory domain of the
threads. The kernel objects of ThingSet++ are in a library of their own,
`thingset++_kernel`, which must **not** be put there: the kernel ignores a kernel
object that lies in memory that user threads can write.

```cmake
foreach(library thingset++ app)
    set_property(TARGET zephyr_property_target APPEND PROPERTY COMPILE_OPTIONS
                 "-l" $<TARGET_FILE_NAME:${library}> "my_partition")
endforeach()
```

### 2. Give each thread the use of the transports, in supervisor mode

One call per transport, for every thread that calls into it, made in supervisor mode
before the thread first does so. The thread has to exist: create it with a delay of
`K_FOREVER` (`SYS_FOREVER_MS` with `K_THREAD_DEFINE`) and start it after the calls. A
thread defined with `K_THREAD_DEFINE` exists once `main()` runs, not before.

```cpp
#include <thingset++/can/zephyr/thingset_can_access.h>
#include <thingset++/ip/sockets/thingset_ip_access.hpp>

int main()
{
    thingset_can_grant_access(canDevice, thingsetThread);     // once per controller
    thingset_ip_grant_access(socketServerTransport, thingsetThread);
    k_thread_start(thingsetThread);
    ...
}
```

The calls give access to the kernel objects of the transport and to the CAN controller
or the sockets, and a small resource pool for threads that have none. They start no
thread and make no memory accessible. What they give ends with the thread.

A thread that only publishes reports needs the call too.

### 3. Start the transports from the user thread

`bind()`, `listen()`, `subscribe()` and `connect()` start the threads of ThingSet++ the
first time they are needed, as user threads when the caller is one. Two things follow.

- **Priority.** A user thread cannot start a thread of a higher priority than its own.
  A caller of a lower priority than the thread to be started gets `false` back (and an
  error in the log), not a fault. Give the calling thread the priority of the
  ThingSet++ threads, or a higher one.
- **Access is inherited.** The threads of ThingSet++ have the access that the thread
  which started them had at that moment, and it is they that run the application's
  code: request handlers run in the ISO-TP thread (requests over CAN) or in the handler
  thread of the socket server (requests over IP), callbacks for reports and control
  messages in a subscription thread. Whatever that code uses has to be given to the
  starting thread *before* it starts them: the EEPROM device for persistence, the
  application's own semaphores, mutexes and timers. A gateway that passes requests
  from IP on to CAN needs both transports granted before `listen()`.

### 4. Keep what the threads share out of the stacks

A user thread cannot reach the stack of another. Interfaces, transports, servers, the
buffers they are given and the options given to `isotp_fast_bind()` are all reached
into by the threads of ThingSet++: they have to be in static storage, in the partition.
A client transport made as a local variable works in supervisor mode and ends in a
memory protection fault in user mode.

### 5. Size the threads

- Request handlers run on the stack of the ISO-TP thread
  (`CONFIG_ISOTP_FAST_THREAD_STACK_SIZE`) or of the socket handler thread
  (`CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_STACK_SIZE`), both 2 KB by default.
  That is enough for requests on values in memory. It is not enough for a handler that
  saves to the EEPROM, which took 2.4 KB (socket handler) and 2.7 KB (ISO-TP) on a
  Cortex-M7 with the default chunk size: 4 KB is a starting point for an application
  that offers that.
- `CONFIG_MAX_THREAD_BYTES` has to cover every thread of the image: one bit per thread,
  16 threads by default.
- A subscription keeps a decoder for each node that it receives from, out of a pool of
  `CONFIG_THINGSET_PLUS_PLUS_SUBSCRIPTION_MAX_SENDERS`. The reports of a node beyond that
  number are dropped.
- With user mode the heap of the C library can be much smaller than without
  (`CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE`): 2 KB by default with an MPU. Size it for what
  the application and its callbacks allocate.

### 6. Leave room for the kernel object table

Zephyr sizes its table of kernel objects in one link pass and generates it again in the
next, where it can come out 256 bytes larger. The link then fails with "did not reserve
enough space for kobject rodata": set `CONFIG_KOBJECT_RODATA_AREA_EXTRA_BYTES=272` (the
default is 16).

## What a thread gets that has not been given a transport

A user thread that uses the CAN transport without the call above is ended by the
kernel at its first attempt. One that uses the sockets of the server is turned away:
`publish()` returns `false`.

## Tests

Every Zephyr test of the transports has a scenario in user mode (`userspace.conf`),
and `tests/zephyr/userspace` tests what is specific to it. The native targets have no
user mode. Three kinds of target do:

- `qemu_x86`. Quick, but it does not stop a thread that reaches into the stack of
  another.
- An emulated Cortex-M55 with a memory protection unit, which does. From Zephyr 4.0 on:

  ```
  ./scripts/twister -T tests/zephyr/userspace -p mps3/corstone300/an547
  ```

  On Zephyr 3.7 the board is called `mps3/an547` and its files have to be named:

  ```
  west build -b mps3/an547 tests/zephyr/userspace -t run -- \
      -DDTC_OVERLAY_FILE=boards/mps3_corstone300_an547.overlay \
      -DEXTRA_CONF_FILE=boards/mps3_corstone300_an547.conf
  ```

- A microcontroller. The tests have board files for the STM32H735G-DK; its two CAN
  controllers, wired to each other, are what the `two_controllers` scenarios of
  `tests/zephyr/can` need.
