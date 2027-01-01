# REF1 integration contract

## DummyStudio sliders from 1.0.4

USB CDC accepts `&q1,q2,q3,q4,q5,q6,` followed by LF or CRLF. The last comma terminates the sixth angle. This form inherits the current joint speed. Only USB joint commands with exactly six separators have this exception. An empty intermediate field, an extra comma after speed, a non-finite value, stale position feedback or an out-of-range target cannot start a move. USB `&` lines that take over 500 ms to assemble expire. A slider sends all six targets. J2 must be at least −73° for an ordinary planned target, including when moving only J6.

Continue to use six numeric fields or seven including a positive speed up to 100 on UART4 and WSS. The first numeric response indicates queue space, with 255 for rejection. Check the subsequent result and measured positions separately. An `ok` in interruptible mode acknowledges planning and does not confirm physical arrival.

## Upgrade

Wire on UART4 115200 8N1 and USB CDC. All frames ASCII terminated by LF, accept CRLF. Ignore unrelated lines. Application and boot accept `?REF` returning one line `REF1 A 1.0.0 - idle 0` (fields space separated: REF1, running or last-good slot A/B, version major.minor.patch, previous version or -, state idle/checking/boot/upload/recovery, reason 0 normal/1 auto rollback/2 manual). App marker `DMYREF01:1.0.0`. In recovery with no valid slot report B 0.0.0 - recovery 0 so host uploads A. Query after a requested maintenance reboot. For cold recovery explicitly send the maintenance handshake during the boot window. Boot remains on explicit entry or valid maintenance handshake; don't hold up normal boots on a status poll when not requested.

App command `!REF UPDATE ISOLATED` only after safe confirmation, app disabled with no motion and no pending operations. A successful request replies `REF1 REBOOT`, delay 250ms then reset to BL. Else `REF1 ERR BUSY`. Boot accepts this command idempotently and responds `REF1 READY` in maintenance, extends idle window. USB re-enumerate. If already boot/recovery proceed directly. Clients wait for boot/recovery before data; wait for idle to verify results (up to 60s including trial + second reboot). No reset on queries. No automatic re-enable.

BL same wire: ASCII uppercase commands, hex data (upper/lower accepted), offsets decimal. One writer, strict sequential, reply after durable write. No blind retries after lost ACK, cancel or verify. SHA-256 and signed header are authoritative.

| line | response |
|---|---|
| REF1 START <320hex signed header for inactive slot> | REF1 READY |
| REF1 DATA <offset> <hex data 1..512 bytes> | REF1 OK <nextOffset> |
| REF1 FINISH | REF1 REBOOT |
| REF1 ABORT | REF1 ABORTED |
| REF1 ROLLBACK | REF1 REBOOT |

Errors `REF1 ERR <shortCode>`. Start timeout 15s, DATA 3s, FINISH/ROLLBACK 10s. Allow upload idle timeout 30s, explicit boot idle 60s, then leave for last good app if present. BL replies then resets after 250ms. PC and Android USB users supply one complete signed package per PACKAGE.md, verify, select opposite slot only.

ESP endpoint GET /api/ref = {"model":"DUMMY-F405RG","slot":"A","version":"1.0.0","previous":"","valid":true,"state":"idle","capacity":392704,"written":0,"reason":0}. POST /api/ref/start 160B single-slot signed header, /api/ref/chunk <=4096 X-Offset, /api/ref/finish /api/ref/abort /api/ref/rollback empty. All POST X-Arm-Safe: isolated, current session, HTTP 200 ready/ok/restarting/aborted/restarting. ESP handles !REF handshake + chunk split. Authenticated maintenance, clamp individual chunks to 1024 if needed, client timeout >=40s. No automatic reconnect replay of motion.

## Controller status from 1.0.38

With a compatible bridge (4.2.24 or later) or direct USB, send `?STATE` for a single read-only snapshot. The controller neither initiates bus traffic nor advances a motion timer in response. The ASCII response is terminated by CRLF.

~~~text
STATE1 ms session enabled fresh normal recent settled arrivalMissing finishMissing qCSV mACSV CRC
~~~

- `ms` is a wrapping unsigned 32-bit millisecond clock. `session` identifies the enable cycle and is zero before the first enable.
- The next five fields are strictly 0 or 1. `enabled` reports software enable. `fresh` requires both position and commanded-current feedback from all six nodes within 50 ms. Current polling is inactive while disabled. A 0 here can coexist with valid positions from `#GETJPOS`.
- `normal` reports controller readiness including configuration, bus state and operating mode. `recent` requires an enabled control tick within 20 ms. `settled` also requires fresh measurements, all arrival flags, an empty queue and a completed initial batch.
- `arrivalMissing` and `finishMissing` are decimal masks. Set bits identify missing controller arrival and raw driver FINISH flags respectively, from bit 0 for J1 through bit 5 for J6. The two checks are independent.
- `qCSV` and `mACSV` each contain six signed decimal integers in J1–J6 order. Angles use hundredths of a degree. Currents are drive setpoints in mA. They do not measure phase current or output torque.
- `CRC` is four uppercase hexadecimal digits of CRC-16/CCITT-FALSE over all ASCII bytes up to, but excluding, the final space before the CRC. Reject malformed, stale or inconsistent feedback. A status query does not grant motion permission.

The J6 speed capability query remains `?J6`. The additional controller diagnostics `?J6DIAG`, `?J6DCE` and `?J6LOG` are separate from this status frame and require the controller's native interface. The bridge only forwards commands from its explicit allowlist.
