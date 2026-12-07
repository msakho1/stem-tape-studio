# STEM TAPE — Song Library USB Protocol (the `L` verb)

**Protocol version 1 · firmware st78 and later · fast upload stream: st79 and later (§14)**
Source of truth: `firmware/stemtape_player/src/st_lib_proto.h`, `st_lib_proto.c`,
`st_lib.h`, and for the stream `st_fastup.h`, `st_fastup.c`. Every byte
sequence in §11 and §14 was produced by running those files, not written by
hand.

This is the complete companion-side specification. Nothing in it has to be
inferred from the firmware.

---

## 1. What this adds, and what it does not change

A device running st78 can hold up to **64 songs** and an ordered **playlist**.
The companion manages them with one new verb, `L`, inside the transfer mode it
already uses.

Unchanged, byte for byte:

| | |
|---|---|
| Entering transfer mode | the 8-byte magic `SP1XFER!` |
| `P` ping, `R` block read, `F` flush, `X` exit | as before |
| `Q` capability query | same 100-byte `STCP` reply + 12-byte `STBC` extension. Two fields can now take new values — see §3 |
| `U` verified sector | same 17-byte header, 8192-byte payload, 14-byte reply, same status codes |
| The song image | the planar v1.3 image the companion already builds: four stems, stem-major, 2048-byte groups of 510 frames |
| The per-stem and song checksums | FNV-1a 32-bit, as in the STIX record |

New: the `L` verb (§4–§8), one capability bit and one format value in the `Q`
reply (§3).

**st79 adds one thing and changes nothing above:** an optional *stream* for
the sectors of an upload (§14), announced by a second capability bit (§3.4)
and opened with a new `L` command (`STREAM`, §6.14). `BEGIN`, `U`, `COMMIT`
and every other command behave exactly as in st78. A companion that does not
know about the stream keeps working, unmodified, against st79.

**The device is the authority.** It assigns song IDs, decides where a song is
stored, and owns the playlist order and the selection. The companion asks and
is told; it never computes a block address or an ID.

---

## 2. Conventions

- All integers are **little-endian**. `u8`, `u16`, `u32`.
- A *block* is 512 bytes. A *sector* is 16 blocks = 8192 bytes = 510 frames of
  four-stem audio (10.625 ms).
- CRC-32 is IEEE 802.3 (reflected polynomial `0xEDB88320`, init `0xFFFFFFFF`,
  final XOR `0xFFFFFFFF`) — the same one `U` uses, the same as zlib's `crc32`.
- Text is UTF-8, NUL-padded, **not** guaranteed NUL-terminated. Truncate on a
  character boundary, never mid-codepoint.

---

## 3. Capability discovery

Send `Q` exactly as today and parse the `STCP` reply exactly as today. Two
things in it are new.

### 3.1 Flag bit 12 — "this firmware answers `L`"

`flags` is the `u32` at offset 12 of the 96-byte capability structure (offset
16 of the reply, after the `STCP` tag).

```
CAP_MULTI_SONG = 1 << 12 = 0x00001000
```

| `flags & 0x1000` | Meaning | What to do |
|---|---|---|
| clear | Firmware older than st78 (or not Stem Tape) | Use the existing single-song workflow. **Never send `L`**: old firmware ignores the byte silently and the next bytes would be misread as commands. |
| set | st78 or later | Send `L` INFO (§6.1) to learn the storage mode. |

Never infer multi-song support from a version number.

### 3.2 `formatMinor` — which storage is on the device

`formatMinor` is the `u16` at offset 10 of the capability structure.

| `formatMajor.formatMinor` | Storage | Single-song (v1.3 A/B) workflow | `L` mutations |
|---|---|---|---|
| `1.3` | v1.3 A/B index ("legacy") | works exactly as before | refused with `NOT_LIBRARY` until `INIT` |
| `1.4` | a committed catalog ("library") | **refused by the device** — no A/B session opens | available |

An existing companion build requires `formatMinor === 3`, so it already
treats a library device as read-only. That is deliberate: it is how an old
companion is kept from writing half the storage pool over a playlist.

`protoMinor`, `stixVersion` and every other field are unchanged.

### 3.3 Decision table

```
Q reply absent / firmwareId wrong      -> not a Stem Tape device: read-only
flags & 0x1000 == 0                    -> LEGACY FIRMWARE: existing workflow only
flags & 0x1000 != 0  -> send L INFO
    INFO.mode == 1 (LEGACY)            -> multi-song firmware, v1.3 storage.
                                          Offer "Upgrade to a song library" (INIT).
                                          The existing workflow still works until then.
    INFO.mode == 2 (LIBRARY)           -> full multi-song UI
    INFO.mode == 3 (CORRUPT)           -> library unreadable. Offer erase (INIT with FORCE).
    INFO.mode == 0 (UNAVAILABLE)       -> storage not usable. Read-only.
```

### 3.4 Flag bit 13 — "this firmware has the upload stream" (st79)

```
CAP_FAST_UPLOAD = 1 << 13 = 0x00002000
```

| `flags & 0x2000` | Meaning | What to do |
|---|---|---|
| clear | st78, or a build without the stream | Upload sectors with `U`, as today. **Never send `STREAM`** (st78 answers `UNKNOWN_OP`, which is harmless, but there is no reason to ask). |
| set | The stream is available | Read `INFO` bytes 60–63 (§6.1) for its parameters; upload sectors with §14. `U` still works. |

Bit 13 is never set without bit 12.

---

## 4. Frame format

One request, one reply. The device never sends anything unsolicited.

### 4.1 Request

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | `0x4C` (`'L'`) |
| 1 | 1 | `op` |
| 2 | 2 | `len` — payload length, `u16`, **0…336** |
| 4 | `len` | payload |
| 4+`len` | 4 | `crc32` over bytes **1 … 3+`len`** (`op`, `len`, payload — not the `'L'`) |

### 4.2 Reply

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | `0x6C` (`'l'`) |
| 1 | 1 | `op` — echo of the request's |
| 2 | 1 | `status` — §5 |
| 3 | 2 | `len` — reply payload length, `u16`, 0…336 |
| 5 | `len` | payload |
| 5+`len` | 4 | `crc32` over bytes **1 … 4+`len`** (`op`, `status`, `len`, payload) |

Read 5 bytes, then `len + 4` more. Verify the CRC before using anything.
Most error replies have `len == 0`; two carry a payload (noted in §6).

### 4.3 Framing failures

If the device cannot read a whole request — fewer bytes arrive than `len`
promised, or `len > 336` — it drains its receive buffer and sends a single raw
byte **`0x45` (`'E'`)** instead of a framed reply, exactly as `R` and `W` do.

So: read the first byte of the reply. `0x6C` → a framed reply follows.
`0x45` → framing was lost; wait 50 ms, discard anything buffered, and resend.

### 4.4 Timeouts

| | Device-side | Recommended host-side |
|---|---|---|
| Between `'L'` and the 3 header bytes | 1 000 ms | send the whole frame in one write |
| Header to end of payload + CRC | 2 000 ms | — |
| Reply to `INFO`, `LIST`, `GET`, `SELECT`, `ABORT`, `UPLOAD_STATUS`, `STATS`, `STREAM`, `XSTATS` | — | 2 000 ms |
| Reply to `BEGIN`, `DELETE`, `REORDER`, `COMMIT`, `INIT` (they write and flush the catalog) | — | 15 000 ms |
| Reply to `VERIFY` (reads up to 64 sectors) | — | 10 000 ms |
| Transfer mode idle (no command byte at all) | **15 000 ms**, then the device leaves transfer mode by itself | send `L` `INFO` as a keep-alive if the UI is waiting on the user |

Leaving transfer mode — by `X` or by idle timeout — **discards an open
upload**. Nothing it wrote is referenced, so nothing needs cleaning up.

---

## 5. Status codes

The `status` byte of every reply. These numbers are permanent.

| # | Name | Meaning | What the companion should do |
|---|---|---|---|
| 0 | `OK` | | |
| 1 | `BAD_CRC` | Request CRC wrong, or (COMMIT) the song descriptor's own CRC wrong | Resend. If it persists, a bug in the builder. |
| 2 | `BAD_LENGTH` | Payload length wrong for this `op` | Bug. |
| 3 | `UNKNOWN_OP` | `op` not implemented by this firmware | Feature-detect: treat as "not supported". |
| 4 | `NOT_LIBRARY` | Storage is v1.3; this needs a catalog | Offer `INIT`. |
| 5 | `ALREADY_INIT` | `INIT` without FORCE on a device that has a library | Nothing to do — refresh with `INFO`. |
| 6 | `CORRUPT` | No catalog copy validates | Offer erase: `INIT` with FORCE. |
| 7 | `NOT_FOUND` | No song with that ID | Resync (`LIST`). |
| 8 | `FULL` | 64 songs already | Tell the user to delete a song. |
| 9 | `NO_SPACE` | No single free extent that large. **Payload: `free_blocks:u32`, `largest_free_blocks:u32`** | Show how much must be freed. See §9.3. |
| 10 | `BUSY` | The song is being replaced by the open upload | `ABORT` the upload first, or finish it. |
| 11 | `NO_UPLOAD` | `COMMIT` with no upload open | The upload was lost (idle timeout / reconnect). Start that song again from `BEGIN`. |
| 12 | `INCOMPLETE` | Fewer sectors were accepted than the descriptor describes | Send the missing sectors (see `UPLOAD_STATUS`), then `COMMIT` again. |
| 13 | `VERIFY_FAILED` | The audio read back from flash does not hash to the descriptor's stem checksums | `ABORT` and upload that song again. Do not retry `COMMIT`. |
| 14 | `BAD_SONG` | The descriptor fails validation (§7.2) | Bug in the builder. |
| 15 | `STALE` | `expect_generation` is not the device's current generation | Resync (`INFO` + `LIST`), then let the user retry. |
| 16 | `IO` | An eMMC read, write or read-back failed | Retry once; then report a device fault. The library is as it was before the command. |
| 17 | `BAD_ORDER` | `REORDER` list is not a permutation of the playlist | Resync and rebuild the order. |
| 18 | `UNAVAILABLE` | No usable storage layout | Read-only. |
| 19 | `LEGACY_UNSAFE` | The v1.3 song cannot be adopted as it is | Offer `INIT` without ADOPT (the song is not carried over) or cancel. |
| 20 | `BAD_ARG` | An argument is out of range | Bug. |
| 21 | `BAD_SEQ` | (st79, `STREAM` only) `first_seq` is not the upload's next sector, or the upload's running hash is no longer valid. **Payload: `next_seq:u32`, `hash_valid:u8`, 3 reserved bytes** | `hash_valid == 1`: send `STREAM` again with `first_seq = next_seq`. `hash_valid == 0`: `ABORT` and start the song again. |

**Every mutating command is all-or-nothing.** After any non-`OK` status, and
after a reply that never arrived, the library is either exactly as it was or
the change is complete — never in between. If a reply is lost, send `INFO`: a
changed `generation` means the command was applied.

---

## 6. Commands

`op` values, request payloads and `OK` reply payloads. Offsets are within the
payload.

### 6.1 `0x01` INFO — firmware, storage, selection

Request: empty.
Reply: **64 bytes**.

| Off | Size | Field | Notes |
|---|---|---|---|
| 0 | u16 | `lib_proto_version` | `1` |
| 2 | u8 | `mode` | `0` UNAVAILABLE · `1` LEGACY (v1.3 storage) · `2` LIBRARY · `3` CORRUPT |
| 3 | u8 | `max_songs` | `64` |
| 4 | u16 | `song_count` | |
| 6 | u16 | `selected_position` | `0xFFFF` if there are no songs |
| 8 | u32 | `selected_song_id` | `0` if none |
| 12 | u32 | `generation` | See §8.1. `0` on v1.3 storage |
| 16 | u32 | `pool_start_block` | informational |
| 20 | u32 | `total_blocks` | the song pool |
| 24 | u32 | `used_blocks` | sum of all songs |
| 28 | u32 | `free_blocks` | `total − used` |
| 32 | u32 | `largest_free_blocks` | the biggest song that can be uploaded right now |
| 36 | u32 | `device_blocks` | the whole eMMC, as the card reports it |
| 40 | u16 | `block_bytes` | `512` |
| 42 | u16 | `blocks_per_sector` | `16` |
| 44 | u8 | `upload_open` | `1` while a `BEGIN` is outstanding |
| 45 | u8 | `legacy_blank` | mode 1 only: `1` = the v1.3 index has never been initialised |
| 46 | u16 | `max_payload` | `336` |
| 48 | 8 | `build_tag` | ASCII, NUL-padded: `"st78"` |
| 56 | u32 | `next_song_id` | informational |
| 60 | u8 | `stream_version` | **st79.** `0` = no stream (st78 sends 0 here). `1` = §14 |
| 61 | u8 | `stream_window` | sectors the host may have outstanding: `6` |
| 62 | u16 | `stream_rx_chunk_max` | diagnostic: the largest USB receive transfer the device can arm, `1024` |

`build_tag` is `"st79"` on this firmware. Bytes 60–63 were reserved and zero
in st78, so a parser that ignores them is still correct.

Bytes = blocks × 512. **Total storage** = `total_blocks × 512`,
**occupied** = `used_blocks × 512`, **available** = `free_blocks × 512`,
**largest single upload** = `largest_free_blocks × 512`.

Works in every mode, including v1.3 storage.

### 6.2 `0x02` LIST — the playlist

Request: empty.
Reply: `8 + 4 × count` bytes.

| Off | Size | Field |
|---|---|---|
| 0 | u32 | `generation` |
| 4 | u16 | `count` |
| 6 | u16 | reserved |
| 8 | u32 × count | song IDs **in playlist order** |

On v1.3 storage holding a song this returns one ID, `1`.

### 6.3 `0x03` GET — one song's metadata

Request: `song_id:u32`.
Reply: **324 bytes** — `position:u16`, `reserved:u16`, then the 320-byte song
descriptor (§7).

Verify the descriptor's own CRC (§7.1).

### 6.4 `0x04` INIT — create the library

Request: `flags:u32`.

| Flag | Value | Meaning |
|---|---|---|
| `ADOPT_LEGACY` | `0x01` | Keep the v1.3 song. It becomes song ID `1`. Its audio is not moved or re-uploaded. |
| `FORCE` | `0x02` | Permit erasing an existing or corrupt library. |

Reply: `generation:u32`, `first_song_id:u32` (`1` if a song was adopted, else `0`).

| Device state | flags | Result |
|---|---|---|
| v1.3 storage, has a song | `0x01` | library of one song (the adopted one) |
| v1.3 storage, has a song | `0x00` | empty library; the old song is not carried over |
| v1.3 storage, blank | any | empty library |
| library | without `FORCE` | `ALREADY_INIT` |
| library | with `FORCE` | **all songs gone**; empty library |
| corrupt | without `FORCE` | `CORRUPT` |
| corrupt | with `FORCE` | empty library |

After `OK`, `Q` reports format `1.4`.

**One-way.** There is no command that returns a device to v1.3 storage. A
firmware older than st78 flashed afterwards will see blank storage.

### 6.5 `0x05` BEGIN — open an upload

Request: **12 bytes**.

| Off | Size | Field |
|---|---|---|
| 0 | u32 | `expect_generation` (`0` = do not check) |
| 4 | u32 | `block_count` — the song image length in blocks: `16 × ceil(frames / 510)` |
| 8 | u32 | `replace_song_id` — `0` for a new song |

Reply: **12 bytes**.

| Off | Size | Field |
|---|---|---|
| 0 | u32 | `start_block` — where sector 0 goes |
| 4 | u32 | `block_count` — echo |
| 8 | u32 | `sector_count` — `block_count / 16` |

Then send each sector with the existing `U` verb, in order, with
`seq = 0,1,2…` and **`dest_block = start_block + 16 × seq`**.

- Only one upload can be open. A new `BEGIN` replaces any open one.
- `replace_song_id ≠ 0`: the old audio stays in place **and stays playable**
  until `COMMIT`. The new copy therefore needs its own free space. If there is
  not enough, `NO_SPACE` — see §9.3.
- `NO_SPACE` reply payload: `free_blocks:u32`, `largest_free_blocks:u32`.
- `BEGIN` resets the transfer statistics (§6.13).

### 6.6 `0x06` COMMIT — verify and publish the upload

Request: **324 bytes** — `position:u16`, `reserved:u16` (0), then the 320-byte
song descriptor (§7).

`position`: where a **new** song goes in the playlist. `0` = first;
`≥ song_count` (use `0xFFFF`) = append. Ignored for a replacement, which keeps
its position.

Reply: **12 bytes** — `song_id:u32`, `generation:u32`, `position:u16`,
`reserved:u16`.

The device, in order:

1. checks the descriptor's CRC → `BAD_CRC`
2. validates it (§7.2) against the extent `BEGIN` allocated → `BAD_SONG`
3. checks every sector was accepted → `INCOMPLETE`
4. compares the four stem hashes it accumulated **from read-back** with the
   descriptor's `stem_checksums` → `VERIFY_FAILED`
5. writes the catalog. Only then is the song playable.

`OK` means: the audio on flash hashes to your checksums, the catalog is
flushed, and the upload is closed. For a replacement the old audio's space is
now free.

### 6.7 `0x07` ABORT — drop the open upload

Request: empty. Reply: empty. Always `OK`, whether or not one was open.

### 6.8 `0x08` DELETE

Request: `expect_generation:u32`, `song_id:u32`.
Reply: `generation:u32`.

The audio's space is free immediately. If the deleted song was the selected
one, the song that took its playlist position becomes selected (the last song
if it was last).

### 6.9 `0x09` REORDER — set the playlist order

Request: `8 + 4 × count` bytes.

| Off | Size | Field |
|---|---|---|
| 0 | u32 | `expect_generation` |
| 4 | u16 | `count` — must equal the device's `song_count` |
| 6 | u16 | reserved |
| 8 | u32 × count | every song ID, once each, in the new order |

Reply: `generation:u32`.

**No audio is moved or re-sent.** The device rewrites two 512-byte blocks.
Always send the complete order, not a delta. The selection stays on the same
song.

### 6.10 `0x0A` SELECT — choose the current song

Request: `song_id:u32`.
Reply: `position:u16`, `reserved:u16`.

Stored on the device and survives power cycles. Takes effect when transfer
mode ends: the song is loaded, stopped, at its beginning.

### 6.11 `0x0B` UPLOAD_STATUS — where an upload has got to

Request: empty.
Reply: **20 bytes**.

| Off | Size | Field |
|---|---|---|
| 0 | u8 | `open` |
| 1 | u8 | `hash_valid` — `0` means the sectors arrived out of order and `COMMIT` will fail: `ABORT` and start again |
| 2 | u16 | reserved |
| 4 | u32 | `start_block` |
| 8 | u32 | `block_count` |
| 12 | u32 | `next_seq` — the next sector the device expects |
| 16 | u32 | `replace_song_id` |

Use it to resume after a hiccup **within the same transfer-mode session**:
continue from `next_seq`.

### 6.12 `0x0C` VERIFY — re-hash a stored song from flash

Request: **8 bytes** — `song_id:u32`, `max_sectors:u16` (1…64), `restart:u8`,
`reserved:u8`.
Reply: **12 bytes** — `state:u8`, 3 reserved, `sectors_done:u32`,
`sectors_total:u32`.

| `state` | |
|---|---|
| 0 | running — call again with `restart = 0` |
| 1 | passed — every stem hashes to the stored record |
| 2 | failed — the audio on flash is damaged |

Call with `restart = 1` first, then repeat with `restart = 0` until `state ≠ 0`.
`sectors_done / sectors_total` is a progress bar. Each call reads at most
`max_sectors` sectors (64 = 524 288 bytes).

Optional. `COMMIT` already verified the song when it was uploaded; this is for
a "check this song" button or a post-reconnect audit.

### 6.13 `0x0D` STATS — throughput of the current/last upload

Request: empty.
Reply: **40 bytes**, ten `u32`:

| # | Field | |
|---|---|---|
| 0 | `sectors_ok` | accepted, not counting retries |
| 1 | `retries` | sectors accepted a second time |
| 2 | `errors` | sectors refused |
| 3 | `elapsed_ms` | first sector's header to the last reply |
| 4 | `rx_ms` | of which: receiving payloads over USB |
| 5 | `write_ms` | programming the eMMC |
| 6 | `verify_ms` | read-back, CRC and hash |
| 7 | `max_sector_ms` | the slowest single sector |
| 8 | `sector_bytes` | `8192` |
| 9 | `bytes_per_second` | `sectors_ok × 8192 × 1000 / elapsed_ms` |

These are the device's own measurements. Show `bytes_per_second` in the
diagnostics panel; `rx_ms` vs `write_ms` vs `verify_ms` says where the time
went.

### 6.14 `0x0E` STREAM — open the upload stream (st79)

Only when `flags & 0x2000` (§3.4). Requires an open upload (`BEGIN`).

Request: **8 bytes**.

| Off | Size | Field | |
|---|---|---|---|
| 0 | u32 | `first_seq` | the sector the host will send first. Must equal the upload's next sector: `0` after `BEGIN`, or `next_seq` from `UPLOAD_STATUS` / a `CLOSED` ack when resuming |
| 4 | u16 | `rx_chunk` | `0` = let the device choose (use this). Otherwise the largest USB receive transfer to use, bytes; clamped to `stream_rx_chunk_max`, rounded down to a multiple of 64, minimum 64. `64` selects the st78 receive path — a diagnostic A/B, nothing else |
| 6 | u16 | `flags` | `0`. Anything else → `BAD_ARG` |

Reply: **16 bytes**.

| Off | Size | Field | |
|---|---|---|---|
| 0 | u32 | `next_seq` | echo of `first_seq` |
| 4 | u16 | `window` | `6` |
| 6 | u16 | `burst` | `3` — informational: sectors per eMMC program |
| 8 | u16 | `rx_chunk` | what the device settled on |
| 10 | u16 | `frame_bytes` | `8208` |
| 12 | u8 | `header_bytes` | `16` |
| 13 | u8 | `ack_bytes` | `12` |
| 14 | u8 | `stream_version` | `1` |
| 15 | u8 | reserved | `0` |

Errors: `NO_UPLOAD` (no `BEGIN`), `BAD_ARG` (flags), `BAD_SEQ` (§5, with
payload), `BAD_LENGTH`, `UNKNOWN_OP` (a build without the stream).

**After an `OK` reply the link is no longer in command mode.** The next byte
the host sends must be the first byte of a stream frame (§14), and the next
bytes the device sends are acks. No `L`, `P`, `U` or any other command may be
sent until the stream has ended (`DONE`) or closed (`CLOSED`).

### 6.15 `0x0F` XSTATS — where the upload's time went (st79)

Request: empty. Reply: **96 bytes**, twenty-four `u32`. Valid during and
after an upload, until the next `BEGIN`. All of it is the device's own
measurement.

| # | Field | |
|---|---|---|
| 0 | `mode` | `0` nothing yet · `1` sectors came by `U` · `2` by the stream |
| 1 | `sectors` | verified through the stream |
| 2 | `bursts` | eMMC programs issued |
| 3 | `resends` | times the device asked for a sector again |
| 4 | `dropped` | DATA frames read and discarded (duplicates, or behind a gap) |
| 5 | `rx_waits` | times a frame arrived with no free slot (the host outran the window) |
| 6 | `rx_calls` | receive passes |
| 7 | `rx_bytes` | bytes received by the stream |
| 8 | `rx_us` | µs spent in receive passes (copy + CRC of incoming sectors) |
| 9 | `write_us` | µs programming the eMMC |
| 10 | `read_us` | µs reading back |
| 11 | `crc_us` | µs CRC-32 of the read-back |
| 12 | `hash_us` | µs stem checksums |
| 13 | `ack_us` | µs sending acks |
| 14 | `idle_us` | µs the storage side had nothing received to write — **the link's (or the host's) time** |
| 15 | `stream_ms` | total time streams were open |
| 16 | `burst_max_us` | slowest single program + read-back + check |
| 17 | `commit_ms` | the `COMMIT` command, start to reply |
| 18 | `total_ms` | `BEGIN` accepted → `COMMIT` replied |
| 19 | `rx_chunk` | USB transfer size in use |
| 20 | `write_retries` | programs the device repeated itself before asking the host |
| 21 | `blocks` | the upload's size in 512-byte blocks |
| 22 | `stream_bytes_per_s` | `sectors × 8192 × 1000 / stream_ms` |
| 23 | `total_bytes_per_s` | `blocks × 512 × 1000 / total_ms` — **the sustained end-to-end rate, verification and commit included** |

Words 17, 18 and 23 are zero until `COMMIT` has replied; read `XSTATS`
after it.

---

## 7. The song descriptor (320 bytes)

Used by `GET` (device → companion) and `COMMIT` (companion → device).

| Off | Size | Field | In `COMMIT` |
|---|---|---|---|
| 0 | u32 | `song_id` | send `0` — device assigns |
| 4 | u32 | `start_block` | send `0` — device assigns |
| 8 | u32 | `block_count` | **required**: must equal `BEGIN`'s |
| 12 | u32 | `frames` | **required**: frames per stem |
| 16 | u32 | `sector_count` | **required**: `ceil(frames / 510)` |
| 20 | u32 | `sample_rate` | `48000` |
| 24 | u16 | `channels` | `2` |
| 26 | u16 | `bit_depth` | `16` |
| 28 | u32 | `bpm_q8` | BPM × 256, rounded. `0` = unknown (the beat lights and looping are then disabled for that song) |
| 32 | u32 | `downbeat_frame` | must be `< frames` |
| 36 | u32 × 4 | `original_frames` | per stem, before padding to the common length; informational |
| 52 | u32 × 4 | `stem_checksums` | **required**: FNV-1a 32 of each stem's PCM, `frames × 4` bytes, order vocal, drums, bass, instrument |
| 68 | u32 | `song_checksum` | **required**: FNV-1a 32 of the 16 bytes at offset 52 |
| 72 | u16 | `format_major` | `1` |
| 74 | u16 | `format_minor` | `3` |
| 76 | u32 | `added_generation` | send `0` — device sets |
| 80 | 16 | `content_id` | opaque to the device; stored and returned verbatim (§9.1) |
| 96 | 96 | `title` | UTF-8, NUL-padded |
| 192 | 96 | `artist` | UTF-8, NUL-padded |
| 288 | 28 | reserved | zero |
| 316 | u32 | `crc32` | **required**: CRC-32 of bytes 0…315 |

These are exactly the STIX record's fields the companion already computes,
with longer text fields (96 bytes instead of 60), a `content_id`, and no A/B
slot or generation fields.

FNV-1a 32: offset basis `0x811C9DC5`, prime `0x01000193`, one byte at a time —
the function already used for the STIX `stem_checksums`.

### 7.1 Reading a descriptor

Verify `crc32` over bytes 0…315 **yourself**. The frame CRC around a `GET`
reply cannot tell two intact descriptors apart (a CRC taken across data
followed by that data's own CRC does not depend on the data); it still catches
transmission damage, but the descriptor CRC is the one that identifies the
content.

### 7.2 What `COMMIT` validates (`BAD_SONG` if any fails)

- `format_major == 1`, `format_minor == 3`
- `sample_rate == 48000`, `channels == 2`, `bit_depth == 16`
- `frames > 0`, `sector_count == ceil(frames / 510)`
- `block_count == sector_count × 16` and equals the open upload's
- `downbeat_frame < frames`
- `song_checksum == FNV-1a(stem_checksums as 16 LE bytes)`

`song_id`, `start_block` and `added_generation` in the request are ignored.

---

## 8. Consistency

### 8.1 `generation`

A `u32` that increases every time the catalog changes. Treat it as an opaque
change token: **compare for equality only**. It may increase by more than one
per command.

- Cache `(generation → playlist + descriptors)`. If `INFO.generation` equals
  the cached one, nothing in the playlist or metadata has changed and no
  `LIST`/`GET` is needed. (The selection can change without it — read
  `selected_song_id` from `INFO` every time.)
- Pass it as `expect_generation` to `BEGIN`, `DELETE`, `REORDER`. If someone
  else changed the device since your last read, you get `STALE` instead of
  acting on a playlist that is no longer there.

### 8.2 Song IDs

Assigned by the device at `COMMIT`, never reused — a deleted song's ID is
gone for good. A replacement keeps its ID. IDs are stable across reorders and
power cycles, and are scoped to one library: after `INIT` they start again at
1, so key the companion's local records on **(device identity, song ID)** and
discard them when `INIT` is performed.

---

## 9. Workflows

### 9.1 Sync without redundant uploads

Give every prepared song in the companion a 16-byte `content_id` — the first
16 bytes of the SHA-256 of its planar song image is a good choice. The device
stores and returns it untouched.

```
INFO                       -> generation G, song_count N
if G == cached generation  -> the device's list is the cached one
else LIST, then GET each id not in the cache (or all of them)

for each device song:   match to a local song by content_id
                        (fall back to song_checksum + frames for a song
                         adopted from v1.3 storage, whose content_id is zeros)
local songs with no match on the device   -> "not on device" (offer upload)
device songs with no local match          -> "on device only" (show metadata;
                                             offer delete; audio cannot be downloaded
                                             as a song — only raw blocks via R)
```

Never upload a song whose `content_id` is already on the device.

### 9.2 Upload one song

```
BEGIN(expect_generation = G, block_count, replace_song_id = 0)
   -> start_block, sector_count
for seq in 0 .. sector_count-1:
   U(seq, dest_block = start_block + 16*seq, payload = image[seq*8192 ..])
   -> existing retry rules for U apply unchanged
COMMIT(position, descriptor)
   -> song_id, generation G'
```

`F` is **not** required: `COMMIT` flushes. Sending `F` is harmless.

### 9.3 Not enough space

`BEGIN` → `NO_SPACE` with `free_blocks` and `largest_free_blocks`.

- `block_count > free_blocks`: there is not enough room. Tell the user how
  much to delete: `(block_count − free_blocks) × 512` bytes.
- `block_count ≤ free_blocks` but `> largest_free_blocks`: the space exists
  but is **fragmented**. This firmware does not move audio. The remedy is to
  delete a song adjacent to free space, or delete and re-upload. Say so
  plainly ("free space is split into pieces smaller than this song").
- A **replacement** that fails with `NO_SPACE` because the old and new copies
  cannot coexist: offer "delete the old version first". That is `DELETE` then
  `BEGIN` with `replace_song_id = 0` and `COMMIT` at the old position. The song
  gets a **new ID** in that case; update the local record.

### 9.4 Batch upload

Repeat §9.2 per song. Each `COMMIT` is independent and durable, so an
interrupted batch keeps every song that reached `COMMIT`. Take the new
`generation` from each `COMMIT` reply as the next `expect_generation`. Order
by size descending if several songs are queued and space is tight — large
songs are the ones fragmentation hurts.

### 9.5 Reorder (drag and drop)

Build the complete new ID order and send one `REORDER`. Debounce: send when
the drag ends, not on every hover. On `STALE`, resync and reapply.

### 9.6 Interrupted transfer / reconnection

| What happened | State of the device | What to do |
|---|---|---|
| A `U` reply was lost or errored | upload still open | the existing `U` retry rules; or `UPLOAD_STATUS` → continue from `next_seq` |
| The serial port hiccuped but the device stayed powered, and less than 15 s have passed | still in transfer mode; upload may still be open | **Do not send `SP1XFER!` again** — inside transfer mode its `X` byte is the exit command and would discard the upload. Probe with `P`: if the ping reply comes back, the session is alive; send `UPLOAD_STATUS` and continue. If `P` gets no reply, the device has left transfer mode: send the magic and start that song again. |
| Idle > 15 s, `X`, replug, or power loss mid-upload | upload gone; library unchanged | start **that song** again from `BEGIN`. Songs already committed are safe. |
| Reply to `COMMIT`/`DELETE`/`REORDER`/`INIT` never arrived | either applied or not | `INFO`: generation changed → applied. Then `LIST` to confirm. |
| Power lost during `COMMIT`/`DELETE`/`REORDER` | the library before, or after — never between | same as above |

After a reconnection that needed the magic again: `SP1XFER!` → `Q` → `INFO` →
resync (§9.1) before resuming a queue.

### 9.7 Leaving

Send `X`. If the library or the selection changed, the device loads the
selected song (stopped, at its beginning). The device also leaves by itself
after 15 s of silence.

---

## 10. Compatibility matrix

| Companion | Firmware | Storage | Behaviour |
|---|---|---|---|
| existing | < st78 | v1.3 | as today |
| existing | st78 | v1.3 | **as today** — `Q` differs only by a flag bit it ignores |
| existing | st78 | library | read-only (it requires format 1.3) |
| new | < st78 | v1.3 | flag bit clear → existing single-song workflow |
| new | st78 | v1.3 | `L` INFO/LIST/GET work; offer `INIT`; existing workflow also still works |
| new | st78 | library | full multi-song |
| st78-era (no stream) | **st79** | any | exactly as against st78: `U` is unchanged, bit 13 is ignored |
| stream-aware | st78 | any | bit 13 clear → sectors go by `U` |
| stream-aware | st79 | library | sectors go by the stream (§14); falls back to `U` if the stream cannot be kept open |

---

## 11. Worked examples

Real bytes, produced by the firmware's own protocol code. Device in these
examples: a 5 392-block test device (pool of 1 280 blocks at block 4112)
holding one v1.3 song of 96 blocks.

**INFO on v1.3 storage**

```
>> 4C 01 00 00  25 B3 83 FE
<< 6C 01 00 40 00
   01 00              lib_proto_version 1
   01                 mode 1 = LEGACY
   40                 max_songs 64
   01 00              song_count 1
   00 00              selected_position 0
   01 00 00 00        selected_song_id 1
   00 00 00 00        generation 0
   10 10 00 00        pool_start_block 4112
   00 05 00 00        total_blocks 1280
   60 00 00 00        used_blocks 96
   A0 04 00 00        free_blocks 1184
   A0 04 00 00        largest_free_blocks 1184
   10 15 00 00        device_blocks 5392
   00 02              block_bytes 512
   10 00              blocks_per_sector 16
   00                 upload_open 0
   00                 legacy_blank 0
   50 01              max_payload 336
   73 74 37 38 00 00 00 00    "st78"
   02 00 00 00        next_song_id 2
   00 00 00 00        reserved
   62 59 60 CF        crc32
```

**INIT, adopting the v1.3 song**

```
>> 4C 04 04 00  01 00 00 00  1E DE 0E 4A
<< 6C 04 00 08 00  02 00 00 00  01 00 00 00  FC DD 9D 91
                   generation 2  first_song_id 1
```

**BEGIN — an 80-block new song, expecting generation 2**

```
>> 4C 05 0C 00  02 00 00 00  50 00 00 00  00 00 00 00  18 41 BC 77
<< 6C 05 00 0C 00  70 10 00 00  50 00 00 00  05 00 00 00  A5 41 53 54
                   start_block 4208  block_count 80  sector_count 5
```

Then five `U` frames: `seq 0 → dest_block 4208`, `1 → 4224`, `2 → 4240`,
`3 → 4256`, `4 → 4272`.

**UPLOAD_STATUS after all five**

```
>> 4C 0B 00 00  F3 36 14 F3
<< 6C 0B 00 14 00  01 01 00 00  70 10 00 00  50 00 00 00  05 00 00 00  00 00 00 00  D7 45 9E 81
                   open hash_valid  start 4208    blocks 80     next_seq 5   replace_id 0
```

**COMMIT, appended** (332-byte request: 4 + 4 + 320 + 4)

```
>> 4C 06 44 01  FF FF 00 00  <320-byte descriptor>  <crc32>
      len = 0x0144 = 324     position 0xFFFF = append
   descriptor begins:
      00 00 00 00   song_id 0 (device assigns)
      00 00 00 00   start_block 0 (device assigns)
      50 00 00 00   block_count 80
      1D 08 00 00   frames 2077
      05 00 00 00   sector_count 5
      80 BB 00 00   sample_rate 48000
      02 00 10 00   channels 2, bit_depth 16
      00 66 00 00   bpm_q8 26112 = 102.0 BPM
      ...
<< 6C 06 00 0C 00  02 00 00 00  04 00 00 00  01 00 00 00  9C 44 12 45
                   song_id 2     generation 4  position 1
```

**LIST**

```
>> 4C 02 00 00  7C 0D C5 FC
<< 6C 02 00 10 00  04 00 00 00  02 00 00 00  01 00 00 00  02 00 00 00  14 AB 11 B5
                   generation 4  count 2      id 1         id 2
```

**GET song 2** (333-byte reply)

```
>> 4C 03 04 00  02 00 00 00  7E 4F 1C 9D
<< 6C 03 00 44 01  01 00 00 00  <320-byte descriptor>  <crc32>
                   position 1
   descriptor begins:  02 00 00 00  song_id 2
                       70 10 00 00  start_block 4208
                       50 00 00 00  block_count 80 ...
```

**REORDER to [2, 1], expecting generation 4**

```
>> 4C 09 10 00  04 00 00 00  02 00 00 00  02 00 00 00  01 00 00 00  AA BA 7B E8
                expect 4      count 2      id 2         id 1
<< 6C 09 00 04 00  06 00 00 00  88 D9 97 C4
                   generation 6
```

**SELECT song 2**

```
>> 4C 0A 04 00  02 00 00 00  AD 0A 84 08
<< 6C 0A 00 04 00  00 00 00 00  B7 81 73 6F
                   position 0
```

**VERIFY song 2** (restart, up to 64 sectors — it has 5, so one call finishes)

```
>> 4C 0C 08 00  02 00 00 00  40 00  01  00  DE 0D 60 B2
<< 6C 0C 00 0C 00  01 00 00 00  05 00 00 00  05 00 00 00  89 BB F7 85
                   state 1 = passed   done 5     total 5
```

**DELETE song 1 with a stale generation**

```
>> 4C 08 08 00  01 00 00 00  01 00 00 00  A6 77 85 B6
<< 6C 08 0F 00 00  CE B0 AC EF
         status 15 = STALE, no payload
```

**DELETE song 1 with the current generation**

```
>> 4C 08 08 00  06 00 00 00  01 00 00 00  BF 7E 40 BC
<< 6C 08 00 04 00  08 00 00 00  25 AE E2 E8
                   generation 8
```

**BEGIN for more than fits**

```
>> 4C 05 0C 00  00 00 00 00  00 6A 18 00  00 00 00 00  1C BF E2 0E
<< 6C 05 09 08 00  B0 04 00 00  50 04 00 00  C4 9A 51 65
         status 9 = NO_SPACE   free_blocks 1200   largest_free_blocks 1104
```

(Free is larger than the largest extent: the space left by the deleted song
is not adjacent to the rest.)

---

## 12. Test vectors

Use §11 as unit-test fixtures for the frame builder and parser:

- request CRC: `crc32(01 00 00) = FE83B325` → bytes `25 B3 83 FE`
- request CRC: `crc32(04 04 00 01 00 00 00) = 4A0EDE1E`
- reply CRC covers `op status len_lo len_hi payload…`

A mock device for the companion's tests should implement: the status codes of
§5 exactly, `expect_generation` (§8.1), ID non-reuse, best-fit allocation
(the smallest free extent that fits; lowest address on a tie), and the
`COMMIT` validation order of §6.6.

---

## 13. What the firmware does not do

Stated so the companion does not offer them:

- No download of a song as audio (only raw `R` block reads).
- No renaming or re-tagging in place: metadata changes need a `replace` upload.
- No defragmentation.
- No resuming an upload after transfer mode has ended.
- No automatic advance to the next song at the end of one.
- No compression: the image is PCM. (`format_minor` and the reserved bytes
  leave room for a later compressed format without changing this framing.)

---

## 14. The upload stream (st79)

Optional, faster transport for the sectors of an upload. It replaces only
the run of `U` commands between `BEGIN` and `COMMIT`:

```
st78:   L BEGIN → U U U U … (one per sector, each waits for its reply) → L COMMIT
st79:   L BEGIN → L STREAM → DATA DATA DATA … END → L COMMIT
                               ↑ acks from the device, cumulative
```

`BEGIN`, `COMMIT`, `ABORT`, `UPLOAD_STATUS`, the descriptor and every
integrity rule are unchanged. What a sector goes through on the device is
what `U` did to it, in the same order: programmed, **read back from the
card**, CRC-32 compared with what the host declared, and only then counted
and folded into the stem checksums that `COMMIT` compares.

Use it when `flags & 0x2000` (§3.4). Otherwise use `U`.

### 14.1 Frames (host → device)

Every frame starts with a 16-byte header. Only DATA has a payload.

| Off | Size | Field | |
|---|---|---|---|
| 0 | 1 | `0xA6` | |
| 1 | 1 | `0x59` | |
| 2 | 1 | `type` | `1` DATA · `2` END · `3` QUERY · `4` CLOSE |
| 3 | 1 | `0` | reserved |
| 4 | u32 | `seq` | DATA: the sector's index in the song image (0-based). END: the number of sectors in the upload. QUERY, CLOSE: not interpreted |
| 8 | u32 | `payload_crc` | DATA: CRC-32 of the 8,192 payload bytes. Others: `0` |
| 12 | u32 | `header_crc` | CRC-32 of bytes 0…11 |
| 16 | 8192 | payload | **DATA only**: sector `seq` of the image, exactly as `U` would have carried it |

A DATA frame is 8,208 bytes. The host sends **no destination address**: the
device writes sector `seq` at `start_block + 16 × seq` inside the extent
`BEGIN` reserved, and nowhere else.

| Type | Meaning |
|---|---|
| DATA | one sector |
| END | "that was all of them" — `seq` must equal the count of sectors sent |
| QUERY | "send me an ack now" |
| CLOSE | "I am stopping; close the stream" → the device answers `CLOSED`, reason `HOST` |

Send QUERY and CLOSE as **exactly these bytes** (their content is chosen so
that, should the device already be back in command mode, none of the sixteen
is a command):

```
QUERY   A6 59 03 00 00 00 00 00 00 00 00 00 35 8F DA 04
CLOSE   A6 59 04 00 01 00 00 00 00 00 00 00 D2 94 AC 2A
```

### 14.2 Acks (device → host)

Always exactly 12 bytes. The device sends one whenever it has something to
say; the host never has to ask in normal operation.

| Off | Size | Field | |
|---|---|---|---|
| 0 | 1 | `0xA7` | |
| 1 | 1 | `status` | `0` PROGRESS · `1` DONE · `2` RESEND · `3` CLOSED |
| 2 | 1 | `reason` | for RESEND and CLOSED (§14.5); otherwise `0` |
| 3 | 1 | `free` | receive slots free at that instant, 0…6. Informational |
| 4 | u32 | `next_seq` | **Every sector below this is on flash, read back, matched and hashed. Nothing at or above it is.** |
| 8 | u32 | `crc` | CRC-32 of bytes 0…7 |

Verify the CRC and the `0xA7` tag before believing an ack. Acks are
cumulative: a lost one costs nothing, the next says the same and more.

| Status | Meaning | Host does |
|---|---|---|
| PROGRESS | `next_seq` advanced (or an answer to QUERY / a duplicate) | slide the window; report progress |
| DONE | END was accepted and every sector is verified. **The stream is over and the link is in command mode.** `next_seq` = the sector count | send `L COMMIT` |
| RESEND | something at `next_seq` was lost, damaged or failed on the card | **go back**: send DATA from `next_seq` again, in order, then everything after it (and END again if it had been sent) |
| CLOSED | the stream is over; **the upload is still open** and everything below `next_seq` stands | stop sending; §14.6 |

### 14.3 The window

```
the host may send DATA seq   only while   seq < next_seq + 6
```

with `next_seq` from the most recent ack (initially `first_seq`). That is
the whole of flow control. Up to six sectors may be in flight; do **not**
wait for an ack per sector.

The device has six receive slots and writes three sectors per eMMC program,
so in steady state `next_seq` advances by 3 (sometimes 1 or 2).

A host that overruns the window loses nothing — the device stops reading,
USB back-pressure holds the host's write — but it gains nothing either, and
its own writes will block. Keep to the window.

### 14.4 Rules

1. **One writer.** From `STREAM`'s `OK` reply until `DONE` or `CLOSED`,
   nothing but stream frames may be written to the port. Hold the command
   lock for the whole stream; the keep-alive ping must not fire.
2. **Sectors in order.** DATA `seq` must be `first_seq`, `first_seq + 1`, …
   A sector that is not the next one wanted is discarded (and, if it is
   ahead, RESEND asks for the missing one).
3. **END exactly once per run**, after the last DATA, with `seq` = total
   sector count. If a RESEND arrives after END was sent, resend from
   `next_seq` and send END again.
4. **After END, send nothing.** No QUERY, no CLOSE, no command. Wait for
   DONE or CLOSED (give it 15 s: the card may be finishing three sectors).
   If neither arrives, wait 600 ms more, discard input, and ask
   `L UPLOAD_STATUS`: `next_seq == sector count` means it finished.
5. **Read acks continuously**, and always process every ack already
   received *before* writing the next frame. Never write a frame after a
   CLOSED has arrived.
6. **Do not pause mid-frame.** A frame that has started must arrive whole
   within 3 s, and the next frame within 10 s of the last (when the device
   is not the one that is busy), or the device closes the stream
   (`CLOSED`, `STALL`). Write each 8,208-byte frame with a single write.
7. **Lost ack.** If no ack has arrived for 1 s while sectors are
   outstanding, send QUERY (at most once a second). If nothing for 4 s:
   stop writing frames, wait 600 ms, discard input, `L UPLOAD_STATUS`.
8. **Cancelling.** To stop a stream deliberately while acks are flowing,
   send CLOSE and wait up to 1 s for `CLOSED` (`HOST`); then §14.6.

### 14.5 Reasons

| # | Name | With | Meaning |
|---|---|---|---|
| 0 | `NONE` | PROGRESS, DONE | |
| 1 | `PAYLOAD_CRC` | RESEND | a sector arrived damaged; it was not written |
| 2 | `WRITE` | RESEND | the card refused or timed out a program (after 3 tries on the device) |
| 3 | `READBACK` | RESEND | the card could not be read back |
| 4 | `VERIFY` | RESEND | what was read back is not what was sent |
| 5 | `FRAMING` | CLOSED | a header failed its magic, type or CRC — the byte stream is out of step |
| 6 | `BOUNDS` | CLOSED | DATA `seq` is past the end of the reserved extent |
| 7 | `STALL` | CLOSED | the host stopped mid-frame (3 s) or went quiet (10 s) |
| 8 | `STORAGE_GAVE_UP` | CLOSED | the same sector failed on the card four times running — a device fault |
| 9 | `END_SHORT` | CLOSED | END named a count that is not what arrived |
| 10 | `SEQUENCE` | RESEND | a sector arrived that is neither the one wanted nor one already held |
| 11 | `HOST` | CLOSED | the host sent CLOSE |

RESEND for reasons 2–4 is the device recovering from a storage hiccup; a few
are normal on a long upload, and they are counted in `XSTATS`. Treat any
RESEND the same way: go back to `next_seq`.

### 14.6 After CLOSED

The upload is still open and nothing verified is lost.

1. Stop writing immediately.
2. Wait **600 ms** (the device discards input until the line has been quiet
   for 250 ms, then is in command mode), then discard anything buffered.
3. `L UPLOAD_STATUS`. If `open == 1` and `hash_valid == 1`: resume with
   `L STREAM` at `first_seq = next_seq`. Otherwise `ABORT` and start the
   song again from `BEGIN`.
4. Give up on the stream after three CLOSED for the same song, or after any
   `STORAGE_GAVE_UP`, and send the remaining sectors with `U` (from
   `UPLOAD_STATUS.next_seq`, as in st78). The two paths share the upload's
   state and may be mixed sector-for-sector; only never at the same time.

Leaving transfer mode (`X`, the 15 s idle timeout, disconnect, power)
discards the open upload exactly as in st78. The catalog is untouched and
the partial song was never listed.

### 14.7 Example (generated by the firmware's test rig)

Six sectors; the third is damaged on the way. Times are the model's — only
the order is the protocol's.

```
host    L BEGIN  (expect_generation, block_count 96, replace 0)      → OK, start_block, 96, 6
host    L STREAM 4C 0E 08 00 00 00 00 00 00 00 00 00 1E DA 26 2A
device  reply    6C 0E 00 10 00 00 00 00 00 06 00 03 00 00 04 10 20 10 0C 01 00 27 04 C4 4A
host    DATA     seq=0
host    DATA     seq=1
host    DATA     seq=2      (one payload bit flips on the way)
host    DATA     seq=3
host    DATA     seq=4
host    DATA     seq=5
host    END      seq=6
device  PROGRESS reason=0 next_seq=1
device  PROGRESS reason=0 next_seq=2
device  RESEND   reason=1 next_seq=2          ← sectors 3,4,5 and the END were discarded
host    DATA     seq=2
host    DATA     seq=3
host    DATA     seq=4
host    DATA     seq=5
host    END      seq=6
device  PROGRESS reason=0 next_seq=3
device  PROGRESS reason=0 next_seq=4
device  PROGRESS reason=0 next_seq=5
device  DONE     reason=0 next_seq=6
host    L COMMIT (position, descriptor)                              → OK, song_id, generation, position
```

### 14.8 Test vectors (generated by the firmware's code)

Printed by `firmware/stemtape_player/tests/test_fast_upload.c` from
`st_fu_build_header()`, `st_fu_build_ack()`, `st_libp_request_crc()`,
`st_libp_build_reply()` and `st_lib_proto_handle()`.

```
DATA  seq=7  payload_crc=0x12345678   A6 59 01 00 07 00 00 00 78 56 34 12 DF 0E C3 84
DATA  seq=0  payload[i]=(7·i+3)&0xFF  A6 59 01 00 00 00 00 00 BF F7 5E B6 F2 02 8F F3
             (so CRC-32 of that 8,192-byte payload is 0xB65EF7BF)
END   seq=6                           A6 59 02 00 06 00 00 00 00 00 00 00 8C ED 77 2D
QUERY                                 A6 59 03 00 00 00 00 00 00 00 00 00 35 8F DA 04
CLOSE                                 A6 59 04 00 01 00 00 00 00 00 00 00 D2 94 AC 2A

ack PROGRESS free=5 next_seq=42       A7 00 00 05 2A 00 00 00 D6 F1 C5 C2
ack DONE     free=6 next_seq=6        A7 01 00 06 06 00 00 00 34 90 F6 C9
ack RESEND   PAYLOAD_CRC free=4 next_seq=2   A7 02 01 04 02 00 00 00 3B 9D E0 C6
ack CLOSED   STALL free=6 next_seq=3  A7 03 07 06 03 00 00 00 97 41 B2 74
ack CLOSED   HOST  free=6 next_seq=5  A7 03 0B 06 05 00 00 00 30 DE 1B 26

L STREAM request (first_seq 0, rx_chunk 0, flags 0)
      4C 0E 08 00 00 00 00 00 00 00 00 00 1E DA 26 2A
L STREAM reply OK (next 0, window 6, burst 3, rx_chunk 1024, frame 8208, hdr 16, ack 12, v1)
      6C 0E 00 10 00 00 00 00 00 06 00 03 00 00 04 10 20 10 0C 01 00 27 04 C4 4A
L STREAM reply BAD_SEQ (asked for 3; next_seq 0, hash_valid 1)
      6C 0E 15 08 00 00 00 00 00 01 00 00 00 69 5A 2E E6
L XSTATS request
      4C 0F 00 00 2F 9E 1D F4
```

A mock device for the companion's tests should implement, in addition to
§12: the window (six slots; a seventh outstanding sector is not read until
one is verified), go-back-N on a damaged or out-of-order sector, cumulative
`next_seq`, END accepted only at the right count and only with no sector
owed, `CLOSED` + 250 ms drain, and the idle and stall timeouts.
