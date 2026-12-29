# ihslib: instructions for coding agents

ihslib is a C library for streaming from Steam over Steam Remote Play. These notes are for every coding agent.

## Every fix

1. **Make the fix.**
2. **Test it with a real machine:** a real Steam host streaming to a real client device. Reproduce the problem without the fix first, and note what it looked like: packet counts, sizes, timing.
3. **Write an isolated unit test** that sets up the same condition without a real machine. It has to fail without the fix and pass with it.

All three belong to a finished fix. If no real machine is at hand, say in the pull request that step 2 is still open.

## Backlog lives in GitHub Projects

All triage / follow-up work is tracked at https://github.com/users/mariotaku/projects/4 ("ihslib backlog"). Single-select `Importance` field with `High` / `Medium` / `Low` options.

Field IDs for scripted updates:
- Project: `PVT_kwHOAAyrls4BYqD6`
- Importance field: `PVTSSF_lAHOAAyrls4BYqD6zhTuXQo`
- Option IDs: `High=b557e571`, `Medium=9e0f8009`, `Low=a0505a88`

## How to work a backlog item

**Reverse-engineer first, document in the project body, then implement. Never guess the implementation from a task title.**

For every task picked off the backlog:

1. **RE the Steam binary via a subagent.** Dispatch a subagent to trace the relevant function(s) in Ghidra. Brief it on what you need: function names, expected behavior, magic numbers, retry counts, gating predicates, packet/field layouts, calling convention. Have the subagent **write its findings directly into the project draft item body** via `gh api graphql` `updateProjectV2DraftIssue` — verdicts as prose, decompiled snippets in fenced code blocks, address citations. The subagent must update the project, not just summarize back to you (that protects the main conversation context from huge decompiler dumps).
2. **Read the updated project body** to absorb the findings the subagent wrote.
3. **Implement** against the now-documented behavior, following [Every fix](#every-fix) above. Run small RE follow-ups inline if a detail is missing; if you need a wider trace, dispatch another subagent.
4. **Commit** with a message that references what Steam does and why this change matches it.
5. **Mark the project item Done** (or delete it if the project has no Status field set up) once committed.

The cost of skipping step 1-2 is implementing a plausible-sounding-but-wrong version of Steam's behavior. The user's reference binary is the source of truth; the task title is not.

The subagent rule exists because decompiled function dumps are large — 1000+ lines per call. Running them through a subagent that writes the distilled findings to the project keeps your main context clean and gives the next session (or another agent) a permanent, structured record to read.

## Reaching Ghidra

GhidraMCP serves a plain HTTP API on **port 8089**, from Ghidra's window or from its headless server. Check it with:

```sh
curl -s http://127.0.0.1:8089/check_connection
curl -s http://127.0.0.1:8089/list_open_programs
```

If it is up but the program isn't open, open it:

```sh
curl -s -G http://127.0.0.1:8089/open_program \
  --data-urlencode "path=/streaming_client" --data-urlencode "auto_analyze=false"
```

The Ghidra project is `steamlink`. It also holds `shell`, `streaming_client_920`, `shell_920`, `streaming_client.pi`, `libSLVideo.so.1` and `libstreaming_client_hooks.so`.

**If the Ghidra MCP tools are missing from the session**, use the same API with `curl`. A subagent can do that too:

```sh
curl -s -m 90 -G http://127.0.0.1:8089/force_decompile \
  --data-urlencode "function=0x20c8d0" --data-urlencode "program=streaming_client"
```

Endpoint names differ between GhidraMCP versions. The one above is from the headless server of 7.0.0; 6.0.0 has `/decompile_function` with `address=` instead. `GET /mcp/schema` lists what the running server offers, but it is about 200 KB, so filter it. Always pass `program=`, and use a long `-m` for decompiles.

## Useful Ghidra entry points

The reference program in Ghidra is named `streaming_client`, and the addresses here are from it. `streaming_client_920` is a newer version with different addresses. Some protocol fields changed in it, so check there too before relying on a field. A few high-value classes / address ranges seen so far:

- Video decoder: `CStreamDecoderVideo` ctor `0x20528c`, `DecodeFrame` `0x2055dc`, `OnThink` `0x205ba8`, `CheckOverflow` `0x205fc4`, `FlushPendingData` `0x206134`
- HID input: `CStreamPlayer::OnRemoteHIDMessage` `0x228a64`, `CHIDDeviceReportThread::Run` `0x20c8d0`, `RunHIDDeviceReportThread` `0x21d4c8`, `CHIDDeviceReportGenerator::BCollectReports` `0x240784`, `SendBuffer` `0x2454ec`
- Input channels: `CStreamClient::SendKeyDown` `0x1f99cc`, `SendMouseMotion` `0x1f910c`, `SendMouseDown` `0x1f9654`, `SendMouseWheel` `0x1f94ac`, `SendText` `0x1f9d4c`, `SendLatencyTest` `0x1f8a64`, `CreateInputMark` `0x1fb264`, `GetInputMarkIndex` `0x1f4e30`
- HID send: `CStreamClient::SendRemoteHIDMessage` `0x1fa1c8`
- Audio in: `BInitializeMicrophone` `0x21e490`, `SendMicrophoneData` `0x1f805c`, `CMicrophoneAudioEncoder` `0x19b2d8`
- Common gates: `IsStreaming`, `BStreamingInput`, `BStreamingMicrophone`

## Project-specific conventions

- Timestamps on the wire use `IHS_SessionPacketTimestamp()` units = `1/65536` second (see `src/session/packet.c`). Convert with `IHS_SESSION_PACKET_TIMESTAMP_TO_MILLIS` and `IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS`.
- `IHS_VideoPartialFrame.timestamp` carries the per-fragment sender timestamp (added for the 150 ms stall-detect work). Maintain when adding new code paths that build partial-frame nodes.
- Video frame header fields renamed away from Steam's misnomer: `reserved1` → `subFrameStart`, `reserved2` → `subFrameEnd`, `VideoFrameFlagReserved1Increment` → `VideoFrameFlagSubFrameAdvance`. The wire format and semantics are unchanged.

## Build / verify

```sh
cmake -S . -B build/linux-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build/linux-debug
ctest --test-dir build/linux-debug --output-on-failure
```

On Debian and Ubuntu this needs `libprotobuf-c-dev`, `protobuf-c-compiler`, `libmbedtls-dev` and `libsdl2-dev`.

On every push, CI builds and tests Release against five SDL2 versions, and Debug with ASan+UBSan and with TSan.

### Sanitizers

CMake options:
- `-DIHSLIB_SANITIZE_ADDRESS=ON` (`-fsanitize=address` + `-static-libasan`)
- `-DIHSLIB_SANITIZE_UNDEFINED=ON` (`-fsanitize=undefined`)
- `-DIHSLIB_SANITIZE_THREAD=ON` (`-fsanitize=thread`, mutually exclusive with ASan)

Set `ASAN_OPTIONS=allocator_may_return_null=1` or `TSAN_OPTIONS=allocator_may_return_null=1` as CI does, or the `buffer` test fails.

### Valgrind

Where the sanitizers don't work, as on WSL, run the tests of a normal Debug build with Valgrind. It finds the same memory errors, but no threading races.

```sh
cd build/linux-debug
for t in $(find . -name 'ihstest_*' -type f -executable); do
  valgrind --error-exitcode=99 --leak-check=full --show-leak-kinds=definite \
    --track-origins=yes --errors-for-leak-kinds=definite "$t"
done
```
