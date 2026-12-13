# Control API

Barista's internal [`barista::api::SessionService`](../../core/api/service.h)
models session lifecycle and saved-GamePad operations. The installed Linux
service exposes its [D-Bus adapter](dbus.md). Applications joining a running
session use the [libbarista client](media.md) for media and input. The SDK
does not start pairing or take control of the Wi-Fi adapter.

## Operations

| Method | Request | Result |
| --- | --- | --- |
| `GetStatus()` | None | Current [`SessionStatus`](status.md) |
| `ListGamePads()` | None | Saved `GamePad { mac, name }` records |
| `PrepareSystem()` | None | Ensures required host facilities are available |
| `StartSession(request)` | `StartSessionRequest` | Starts an already-paired GamePad session |
| `Pair(request)` | `PairRequest` | Pairs a GamePad, then starts a session |
| `StopSession()` | None | Stops the caller-owned session |
| `RenameGamePad(request)` | `RenameGamePadRequest` | Updates a saved display name |
| `RemoveGamePad(request)` | `RemoveGamePadRequest` | Removes saved pairing data |

Mutation methods return `std::nullopt` on success or an `Error` on failure.
Transport adapters may execute them asynchronously even though the C++
interface itself is synchronous.

## Requests

```cpp
barista::api::StartSessionRequest start{
    .interfaceName = "wlan1",
    .mode = barista::api::SessionMode::Real,
    .regulatoryCountry = "US",
};

barista::api::PairRequest pair;
pair.interfaceName = "wlan1";
pair.mode = barista::api::SessionMode::Real;
pair.regulatoryCountry = "US";
pair.code = {0, 1, 2, 3};
```

Both request types accept `periodicKeyframes`, which defaults to `false`.
Set it to `true` to refresh the picture after 60 frames without a keyframe.
GamePad recovery requests remain immediate in either mode.

`regulatoryCountry` is optional. When it is an uppercase ISO 3166-1 alpha-2
code and the current Linux regulatory domain is the unset world domain (`00`),
the Linux engine applies it for the session and restores `00` at shutdown. It
does not replace an already configured country, and it skips restoration if
another component changes the domain while Barista is running.

Each session mode has a wire name.

| Enum | Wire name | Behavior |
| --- | --- | --- |
| `SessionMode::Real` | `real` | Screen, audio and controller input through the local media session |
| `SessionMode::Controller` | `controller` | GamePad input exposed through the host virtual-controller path |
| `SessionMode::Desktop` | `desktop` | Desktop capture through libbarista with mouse and keyboard input through the owning GUI and service |
| `SessionMode::GameMirroring` | `game-mirroring` | Desktop capture through libbarista with a virtual controller for games |

Use `SessionModeName()` and `ParseSessionMode()` at adapter boundaries rather
than duplicating string conversion.

### Validation

`ValidInterfaceName()` accepts 1–15 ASCII letters, digits, `_`, `-`, and `.`.
The name cannot start with `-` and cannot be `.` or `..`. A valid name is only
syntactically safe; the backend must still verify that it identifies an
eligible wireless adapter.

Pairing codes contain exactly four digits, each from `0` through `3`. Use
`ParsePairCode()` when receiving text and `PairCodeName()` when serializing the
four-byte representation.

MAC addresses and GamePad names currently have no portable validation helper.
Adapters should treat them as data, not shell fragments or paths.

## Errors

| Code | Meaning |
| --- | --- |
| `Unavailable` | The service or requested backend cannot be reached |
| `InvalidArgument` | A request failed validation |
| `Unauthorized` | The caller was not permitted to perform the operation |
| `Busy` | Another operation or incompatible session is active |
| `Unsupported` | The platform or backend does not provide the capability |
| `Failed` | The operation failed for another reason; inspect `message` |

An adapter should preserve the error category where its transport supports
structured errors. `diagnosticCode` gives failures a stable support identifier,
and `action` supplies user-facing recovery guidance. The D-Bus status map
exposes both fields alongside the human-readable message.

## Ownership and lifecycle rules

- A session has one controlling caller. Other callers may inspect status but
  do not receive the private media endpoint.
- Only the owner may stop an active session through the current Linux service.
- Starting, pairing, stopping, or preparing can require host authorization.
- A caller should wait until `busy == false` before starting another mutation.
- `running` means the engine process exists; `gamePadConnected` separately
  reports whether the physical GamePad is connected.
- Pairing is not a separate long-lived service. A successful pair request moves
  into the requested running mode.

The terminal client (`barista --start` / `barista --pair`, also available as
`barista-cli`) keeps its D-Bus connection alive in the foreground. A second
invocation's `--stop` calls `org.barista.Cli1.Stop` at `/org/barista/Cli1` on the
user's session bus; the owning CLI then calls `StopSession()` on the system
service. This preserves the system service's caller ownership checks.

The normal state progression is:

```text
idle -> preparing -> starting -> runtime -> stopping -> idle
                    pairing --^

Any active phase may transition to failed.
```

Callers must use the returned phase and flags rather than assuming that an
accepted mutation has completed immediately.
