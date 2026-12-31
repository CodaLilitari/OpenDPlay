# OpenDPlay

OpenDPlay is a small C11 library for joining and hosting legacy DirectPlay TCP/IP peer sessions. It runs on Linux, macOS and Windows. A native game can use it alongside its existing network options. Original Windows players keep using their own DirectPlay provider.

This is an early implementation of the subset used by **Jedi Knight: Dark Forces II**. The library handles discovery, player IDs, the player roster and the delivery of game datagrams. The application still owns its game protocol, checksums and reliable message handling.

## Try it without a game

Use CMake 3.16 or later and a C11 compiler. These commands use a disposable build directory next to this checkout.

```sh
cmake -S . -B ../odp-build -DCMAKE_BUILD_TYPE=Release
cmake --build ../odp-build --config Release
ctest --test-dir ../odp-build -C Release --output-on-failure
cmake --install ../odp-build --config Release --prefix "$PWD/../odp-prefix"
cmake -S examples -B ../odp-examples -DCMAKE_PREFIX_PATH="$PWD/../odp-prefix"
cmake --build ../odp-examples --config Release
```

With CMake older than 3.20, run `ctest -C Release --output-on-failure` from the build directory. For MinGW use `-G "MinGW Makefiles"` on both configure commands. Multi-configuration generators place the programs under `Release`.

On a trusted LAN, start `../odp-examples/odp_peer host`. Within 30 seconds, run `../odp-examples/odp_peer 192.168.1.10` on a second machine, substituting the first machine's IPv4 address. For two OpenDPlay processes on one machine, use `127.0.0.1`. Guests on other machines can join the same session. Each peer sends a broadcast every second and replies directly to each sender. Both processes should print nonzero counts for both kinds of messages. The guest exits after ten seconds and the host after 45.

On Windows, `dplay_peer.exe` is an independent comparison peer. It uses Microsoft's `IDirectPlay3A` and `IDirectPlayLobby2A`. Use a **32-bit build of this peer** with the legacy DirectPlay component available. On the 64-bit Windows systems tested, the provider was in `SysWOW64`. OpenDPlay itself can be 64-bit. A 64-bit CMake build of the examples also builds a 64-bit comparison program, which cannot use that 32-bit provider.

To build just the Microsoft peer with an x86 MinGW toolchain, run this from the repository root.

```sh
i686-w64-mingw32-gcc -std=c11 -O2 -static examples/directplay.c -lole32 -o ../dplay_peer32.exe
```

Run the 32-bit program on Windows in place of either `odp_peer` above. Use `host` to host or an explicit IPv4 address to join. Neither example needs Jedi Knight or a gateway.

## Link it

```cmake
find_package(OpenDPlay 0.1 CONFIG REQUIRED)
target_link_libraries(my_game PRIVATE OpenDPlay::opendplay)
```

Set `CMAKE_PREFIX_PATH` to the installed prefix or `OpenDPlay_DIR` to the directory containing `OpenDPlayConfig.cmake`. A source build can also use `add_subdirectory` and the same target. The static library has no third-party dependencies. Windows builds link WinSock and Ole32.

See [the public interface](include/opendplay.h) and [the complete native example](examples/peer.c).

- Allocate a context with `odp_create` for each machine that takes part. Keep calls for a context on one thread.
- Host with `odp_host` or poll `odp_find` using a numeric IPv4 address and the application's 16 GUID bytes in Windows memory order. Strings are zero-terminated UTF-16 code units. The host generates the instance GUID.
- After discovery, pass the selected instance to `odp_join_start`. On success, call `odp_join_poll` until it returns `ODP_OK` or a negative error. `odp_join` is a blocking convenience function for applications that can wait up to five seconds.
- Read the initial roster with `odp_players`. Drain `odp_poll` until `ODP_IDLE` each frame, even during quiet periods. This services incoming requests and keepalives. There is no worker thread.
- A guest can stop polling for a while, for example to load a level. The others admit newcomers without it after two seconds at most, and it meets them when it returns. After a minute of silence it is dropped. A host which stops polling answers nobody until it returns.
- `ODP_SESSION_LOST` ends the session for this player. The host left, was silent for a minute, or has dropped this player in the meantime.
- Send an unreliable datagram with `odp_send`, addressed to a player ID or `ODP_ALL_PLAYERS`. Broadcasts exclude the sender. Player IDs are opaque 32-bit values. Use the roster to map IDs to application slots.
- Use `odp_is_previous_player` when the game's own player list lags behind DirectPlay. It recognizes a previous occupant of our endpoint in the initial roster and a peer replaced by a host introduction at the same IP and TCP port. It remembers up to `ODP_MAX_PLAYERS` superseded application IDs. A matching name, a shared IP or an unknown ID alone does not establish a departure.
- A host can have more players of its own, for example to stand in for people who reach the game over another transport. `odp_add_player` and `odp_remove_player` change them while the session runs, and `odp_send_from` sends as one of them. An event's `recipient` says which of our players a message is for. Guests send a broadcast only once to the host's machine, and it then has `ODP_ALL_PLAYERS` as its recipient.
- Release each context with `odp_close`, including after a failed or cancelled join. Start a fresh context for the next session.

## Compatibility and limits

The first target is a small, trusted IPv4 LAN. OpenDPlay uses UDP 47624 for directed discovery, TCP 2300–2349 for control and UDP 2350–2400 for data. Peers must be able to reach each other in both directions. DirectX 5 can choose other dynamic ports. Only one OpenDPlay host per address space can own the discovery port. Treat session passwords as clear text and use throwaway values.

| Implemented | Scope |
| --- | --- |
| Sessions | One application GUID and listing at a given host, session name, four user fields, optional password and capacity checks |
| Membership | One player for a guest, any number for the host, up to 32 in all, initial roster, late join, leave, rejoin, crash and return, and loss of host |
| Traffic | IPv4 TCP management, peer UDP datagrams up to 4096 bytes, directed and broadcast delivery |
| Providers | DirectX 5 wire version 7 and later DirectPlay wire version 14 in the peer mode tested here |

An OpenDPlay host can replace a missing player at the same IP and TCP port after two quiet seconds, even at capacity. The DirectX 5 provider often picks another port. With keepalives enabled, the host can reclaim a quiet DX5 guest's place early if the guest previously sent data, the return connection has closed, and its original listener explicitly refuses a reconnect. If a CD game searches from the same IP as a missing newer guest in a full session, the host makes the same check for that guest. Discovery can show the updated count on the next refresh. Otherwise the normal timeout applies. A closed sending stream, a shared IP or a matching name alone does not free a place.

Microsoft hosts control their own admission and timeout rules. A returning guest may get a new ID before the old one disappears if there is a free place. A full retail game can require waiting for the old entry to expire. See the [CD recovery checks](docs/CD_RECOVERY.md).

Established peers can recover after a short outage. The library repeats missed introductions when connectivity returns. A lost departure can leave an entry visible for a minute. A guest can still lose a session when an outage interrupts its admission, even if the outage lasts less than a minute.

There is no general COM replacement, DLL installation, lobby launching, IPX, DirectPlay 8, NAT traversal, encryption, groups, guaranteed game-message service or host migration. The library does not translate traffic between unrelated protocols. Multiplayer support in another game depends on that game's session flags, message formats and delivery requirements.

## How this was checked

- [Session tests](tests/session.c) run separate contexts over loopback, including a wrong password, a full or closed session, concurrent joiners, a late peer talking directly to another guest, a host with several players of its own, departure, rejoin and loss of host.
- [CD recovery checks](docs/CD_RECOVERY.md) cover the original and patched games using Microsoft's DirectX 5 provider under Wine, including two guests restarting together, the retail host's old score slots, and level loading. The earlier native Windows games are recorded separately.
- [Recovery tests](tests/recovery.c) end a guest the way a crash does and bring it back on either the same port or a new one. They also queue a complete DX5 request after its sender closes the stream. They admit others past dead, busy and hesitant guests, cut one off while somebody joins, let several join at once and leave during a join, and fill a session up. A newcomer who stops polling as soon as it has joined must be known to the others. On Windows they check that a crashed player does not hide what the others send.
- [Random sessions](tests/random.c) let up to seven peers join, leave, crash, pause and lose their network in any order. Afterwards all who are left must list the same players. In half of the sessions connections take a few frames, as between two real machines. A failure prints the seed which repeats it. This runs on simulated time on Linux.
- [A virtual switch](tests/lan.sh) connects two Linux machines. A guest on the host's own machine uses `127.0.0.1` and one on the other machine does not. Everybody hears everybody.
- [Storms on a virtual LAN](tools/storm/README.md) kill, freeze and disconnect up to nine players, each in a process of its own. Every player must then list and hear the others, and no join may fail without a good reason. This one is started by hand.
- [Short scenes with Microsoft DirectPlay](tests/microsoft/run.ps1) repeat this on Windows Server 2022 and 2025 with a 32-bit `IDirectPlay3A` player on either side. Players crash and return, leave, join past dead, busy and local players or all at once, get back into a full session, hear introductions twice, and are told that they were dropped.
- [Frame tests](tests/frames.c) use synthetic byte vectors for discovery, split and combined TCP frames, and the two arrival orders of system and application players. They include a newer host introducing an older peer and IDs with the high bit set.
- In [native Windows and Linux matches](docs/CD_RECOVERY.md#native-windows-and-linux), CD 1.0 and official 1.01 joined the same Linux host. Each also hosted two Linux guests. Both Linux guests kept a single active row for a returning player, even while the host reported the old ID as active. The [earlier gameplay checks](docs/JEDI_KNIGHT.md) cover checksums, combat, team scores and passwords.
- [Windows Server 2022 and 2025 runs](https://github.com/CodaLilitari/OpenJedaii/actions/runs/52613629029) paired a 32-bit Microsoft peer and a 64-bit OpenDPlay peer over loopback. Each hosted once on each system. Both peers received ten broadcasts and ten directed replies per session.
- Separate sessions paired a native Linux peer with Microsoft DirectPlay under 32-bit Wine in both hosting directions. Manual game tests require your own software. The automated tests contain no Microsoft binaries, game assets or session captures.

## Sources and acknowledgments

The protocol reference is Microsoft's [MC-DPL4CS specification](https://learn.microsoft.com/en-us/openspecs/windows_protocols/mc-dpl4cs/10eeb2a2-da0e-4ce2-98dc-ba1a87092a68). Observations from the original DirectX 5 and newer Microsoft providers informed the compatibility cases. Related prior work includes [jk-cross-server](https://github.com/CodaLilitari/jk-cross-server/tree/main/directplay) and [mrself-de-struct's OpenJKDF2 multiplayer branch](https://github.com/mrself-de-struct/OpenJKDF2/tree/new-multiplayer). This library has its own game-independent implementation. Game-specific packet conversions belong in the consuming engine.

## License

[Apache License 2.0](LICENSE) **with the [AI Attribution Addendum](LICENSE-ADDENDUM.md)**. Redistributors must preserve the credits in [NOTICE](NOTICE). The CMake install includes all three files under `share/licenses/OpenDPlay` by default. Microsoft and game software remain separate.
