# Transports and VM Direction

The shared C++ contracts are the API. D-Bus, AppHook, and a future VM channel
are adapters with different trust and serialization needs.

The [proposed Windows release plan](../windows-release-plan.md) applies this
design to USB radios, investigates native Windows access to built-in Wi-Fi,
and defines clean-install and physical GamePad tests.

## Current transport matrix

| Transport | Control | Video/audio | Input | Scope | State |
| --- | --- | --- | --- | --- | --- |
| In-process C++ contracts | Yes | Yes | Yes | Portable interface | Defined |
| System D-Bus | Yes | No | No | Linux host | Implemented |
| AppHook/MUG1 | No | Yes | Yes | Same Linux user/session | Implemented |
| Legacy `/tmp/drcd.sock` | Legacy commands | No | No | Linux host | Compatibility only |
| Windows guest control | Yes | No | No | Local service to private virtio port | Experimental |
| Windows AppHook | No | Yes | Yes | Session owner to bundled guest | Experimental |

On Windows an application creates `AppHook(false)`, calls
`start("barista://local", error)`, and checks `connected()`. The client discovers
the active guest through the installed service, verifies its process ID with
the Service Control Manager, and requests a short-lived media capability.
The service restricts discovery to the Windows user who owns the radio session.

The connector authenticates the guest and vice versa with independent HMAC
proofs over both parties' random challenges. A dedicated loopback connection
carries length-prefixed MUG1 records over a private virtio port. The guest
reconstructs packet boundaries for the Linux worker's Unix sequenced-packet
socket. Input reports and keyboard results travel back over the same connection.
The client reports a connection only after the guest opens the worker socket.

## Recommended bundled-VM shape

Keep the same application API on every platform and put the platform-specific
radio stack behind one backend adapter:

```text
app/gui + application connector
             |
       barista::api facade
             |
     host transport adapter
             |
   authenticated VM channel
             |
 guest SessionService + media adapter
             |
        DRH radio engine
```

The host adapter should implement or proxy `SessionService`, `MediaProducer`,
and `InputConsumer`. The guest should translate those requests into the same DRH
server/encoder calls used by the native Linux backend. This preserves one API
for the GUI and third-party applications and keeps hypervisor choice out of
`core/api`.

## Requirements for a VM wire protocol

A first protocol version should define:

1. A framed, versioned handshake containing API version, capabilities, role,
   and a fresh session nonce.
2. Structured request IDs, responses, and the shared error categories for every
   `SessionService` operation.
3. Explicit serialization for every [`SessionStatus`](status.md) field, with
   unknown-field tolerance.
4. Separate bounded channels or queues for control, latest-frame video, audio,
   and input so control cannot be starved by media.
5. Authentication tied to the VM instance and host user. TCP loopback alone is
   not an authentication boundary.
6. Deadlines, cancellation, heartbeat behavior, maximum message sizes, and
   reconnection semantics.
7. A negotiated media format. Do not assume host-native integer layout or send
   C++ structs with padding across the boundary.

For a local bundled VM, a hypervisor socket such as virtio-vsock is preferable
when available because it avoids choosing and exposing a host TCP port. A
loopback TCP fallback can use an ephemeral port passed through a protected
launcher channel. Either choice should sit behind the same transport interface.

Container runtimes can package user-space dependencies, but they do not by
themselves solve direct access to the required Wi-Fi adapter/driver. On macOS,
Apple's container facilities still use a Linux virtual-machine boundary, so the
backend needs an explicit, tested device-access strategy as well as this API
transport.

## Migration sequence

1. Make the Linux service implement the shared `SessionService` behavior
   directly, leaving D-Bus as a thin codec/authorization adapter.
2. Add transport-neutral conformance tests for validation, phases, ownership,
   errors, and capability reporting.
3. Define a versioned VM control schema from the shared types.
4. Add bounded media/input channels with the same latest-frame policy as
   `MediaProducer`.
5. Run the same conformance suite against native Linux and VM-backed adapters.
6. Keep AppHook as the application connector unless a cross-platform connector
   transport is deliberately introduced and versioned.

This sequence allows the VM work to proceed without moving privileged radio
logic into the GUI or maintaining two behavioral APIs.
