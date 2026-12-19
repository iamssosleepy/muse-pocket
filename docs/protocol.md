# Pocket BLE status v1

Use the paired Pocket command and status characteristics on the existing encrypted SDK connection. A name is a discovery hint. It does not authenticate a peripheral.

After enabling notifications with ATT MTU ≥ 243, Android writes `E3 50 48 01 01 00 00 00`. The fourth byte opts into status updates for this connection. Older Android builds set that byte to zero. The firmware checks the current connection generation and security state before notifying. Status is sampled at most once per second. The initial snapshot and subsequent changes use a 10-byte notification.

| Offset | Value |
| --- | --- |
| 0–3 | E3 50 53 01 |
| 4 | Bit 0 USB, 1 mobile forecast location, 2 forecast cached, 3 display asleep, 4 eco, 5 Wi-Fi connected, 6 active Muse session via phone, 7 phone selected for new traffic |
| 5 | 0 unconfigured, 1 offline, 2 saved/idle, 3 connecting, 4 reachable, 5 unreachable |
| 6 | Battery percentage 0–100 or 255 if unknown |
| 7 | Unread cards 0–6 |
| 8 | Last forecast attempt, 0 pending, 1 successful, 2 failed |
| 9 | Calendar entries 0–6 |

The status packet excludes titles, message text, coordinates, credentials and VM identifiers. A phone TCP connection alone never sets Muse reachable. The Android client discards status on disconnect.

The text commands `pocket=R15`, `pocket=R30`, and `pocket=R60` apply per-card retention in minutes, using monotonic time. `pocket=Xn` clears only notification cards on 1.7. Legacy firmware interprets Xn as a full Pocket cache reset, so the client follows it with a fresh sync. The phone re-applies retention after connecting.

## Reconnect

Initial pairing uses a direct GATT connection. For a previously selected bonded peer, request Android auto-connect immediately after loss. A five-minute uptime watchdog falls back to bounded retries. Manual reconnect cancels the pending GATT client. Stopping the service closes the client. Background scheduling and system restrictions can affect the observed delay. See [Android BLE background connections](https://developer.android.com/develop/connectivity/bluetooth/ble/background) and [Handler uptime scheduling](https://developer.android.com/reference/android/os/Handler#postDelayed(java.lang.Runnable,long)).

## Weather location

The bonded GATT command accepts `pocket=Llat,lon[,name]` in hundredths of a degree. The optional UTF-8 district or city name is at most 39 bytes. The phone rounds forecast coordinates to a five-unit grid. Coordinates alone replace any existing label. A label-only change for the same coordinates preserves the forecast cache. Reset with `pocket=D`. The serial diagnostic reports only the presence of a name.
