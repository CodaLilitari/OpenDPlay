# Windows retail Jedi Knight and Linux OpenJKDF2 in both hosting directions

These end-to-end tests exercise the [optional OpenJKDF2 provider](https://github.com/shinyquagsire23/OpenJKDF2/pull/586). They check what each game sees, including kills reported by both retail and OpenJKDF2 players. A session appearing in the list only confirms discovery.

OpenDPlay has changed since these runs, mostly in how it handles players who crash, load or lose their network. Those changes were tested with the newer Windows provider and [still need a run with the retail game](handoff.md#what-only-the-retail-game-can-show).

## Tested combination

- The Linux game ran [OpenJKDF2 4e4e056](https://github.com/CodaLilitari/OpenJedaii/tree/4e4e0566342992f8644677a304f7097848ada2bd) with [OpenDPlay a6d9b40](https://github.com/CodaLilitari/OpenDPlay/tree/a6d9b40cdab8c45ba2beccf1e80729d4f849a537) compiled into its Linux x86-64 binary.
- The original English CD 1.0 and official 1.01 executables ran as separate 32-bit processes on Windows 11 Pro. Both loaded the CD's DirectX 5 `dplayx.dll` and `dpwsockx.dll` (4.05.00.0155) from their game folder. dgVoodoo handled graphics.
- Ubuntu 26.04 ran in WSL2 on the same computer. The peers used the private Windows and Linux IPv4 addresses on the WSL virtual network. Both operating systems reported matching TCP endpoints owned by the games. No Wine, gateway, JK Cross Server, GNS relay or protocol translator ran between the games. This tests two operating systems on one computer. Physical LAN and internet conditions are separate tests.

## Native Linux hosting

Use your own retail game and matching, unmodified JK1MP data. Place each participant on a trusted IPv4 network with direct connectivity in both directions. Use separate player names. The host needs UDP 47624 for discovery and receives TCP control and UDP game data. Windows DirectPlay also listens for a TCP connection back from the host. The DirectX 5 provider can use dynamic ports.

1. Follow the [optional build steps](https://github.com/CodaLilitari/OpenJedaii/blob/4e4e0566342992f8644677a304f7097848ada2bd/BUILDING.md#2-compile-the-desired-target). Verify that GNS still appears first and that **DirectPlay TCP/IP (retail JK)** is available as a second choice.
2. On Linux, choose **Multiplayer → Host → DirectPlay TCP/IP (retail JK)**, set four players and rank 4, and select **Jedi Training → Nar Shaddaa Loading Terminal** (`JK1MP:m2.jkl`). Use a normal player host, single level, teams off and no password. Load the map.
3. On Windows, choose **Multiplayer → Join Game → Internet TCP/IP Connection For DirectPlay** in 1.0. Enter the Linux host's IPv4 address without a port. Confirm that the listing shows the selected episode, level, rank and 1 of 4 players. Enter with an eligible character.
4. Wait for live play, then repeat step 3 with 1.01 under another player name. Expect 2 of 4 in the listing before joining, then three distinct names on the scoreboard. Check that all players stay present after a score refresh.
5. Have the host send chat and score one saber kill against the 1.0 character. End the game from the host. Compare all three **Multiplayer Score** screens. Each should retain the late joiner and the same kill, death, self-kill and score values.
6. Repeat with just the 1.01 client on **Bespin Mining Station** (`JK1MP:m4.jkl`). A host self-kill, respawn and a close-range concussion rifle kill which also kills the shooter exercise negative scores.
7. As a separate regression check, return to the menu and use GNS with an ordinary OpenJKDF2 build in both hosting directions. A GNS session and a DirectPlay session are independent.

### Results with Linux hosting

On Nar Shaddaa both versions returned world checksum `0x4a5581b1` for the same advertised seed `0xec69d903`. Both acknowledged the same chat message. The 1.0 guest reported its death, the Linux host credited the kill, and the host sent an identical roster to both guests. All three final screens agreed.

| Level | Player | Score | Kills | Deaths | Self-kills |
| --- | --- | ---: | ---: | ---: | ---: |
| Nar Shaddaa | Linux host | 1 | 1 | 0 | 0 |
| Nar Shaddaa | Windows 1.0 | 0 | 0 | 1 | 0 |
| Nar Shaddaa | Windows 1.01 | 0 | 0 | 0 | 0 |
| Bespin | Linux host | −1 | 1 | 2 | 2 |
| Bespin | Windows 1.01 | 0 | 0 | 1 | 0 |

On Bespin the Linux host and 1.01 client agreed on both rows. The 1.01 client returned `0xe0141478` for seed `0x0f0a1e10`. The seed changes between games. Compare the clients within each new game.

## Native Windows hosting

For the reverse test, keep the same machines, binaries and data. The Windows host used the CD's `dplaysvr.exe` for discovery. This helper receives UDP 47624 separately from the game's traffic. If discovery fails, check the helper's path and network access as well as the game's. Keep connectivity limited to the test peers.

1. In 1.0 on Windows, host Nar Shaddaa using **Internet TCP/IP Connection For DirectPlay** with the settings above. In the Linux game choose **Join → DirectPlay TCP/IP (retail JK)**, enter the Windows IPv4 address, select the session and join. Send chat from Linux. Record a self-kill and respawn.
2. Leave from Linux. Keep the Windows session running. Rejoin with the same name and check that the active player list has two names, each appearing once. The returning player should start at zero. Have the Linux player send chat, self-kill and respawn twice, then score a saber kill against the host. End the match from Windows.
3. In official 1.01 on Windows, host Bespin with **Team play** and a temporary password. Use a throwaway value on a trusted test network. Let the listing refresh several times in Linux. Confirm that the team and password labels appear once each, then join with the matching password. Verify different teams, chat, a guest self-kill and respawn, and a kill credited to the Windows host. End from Windows. Check both **Team Score** and **Multiplayer Score** on both machines.

Windows and Linux agreed on both final scoreboards. The 1.0 host gave the returning Linux guest a new DirectPlay ID in the same game slot. The first roster on rejoin still had the prior name with a zero ID. The host cleared it before admitting the new player. The first active roster after admission had reset the score. The following table records the final rows.

| Windows host | Level | Player | Score | Kills | Deaths | Self-kills |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 1.0 | Nar Shaddaa | Windows | 0 | 0 | 1 | 0 |
| 1.0 | Nar Shaddaa | Linux | −1 | 1 | 2 | 2 |
| 1.01 | Bespin | Windows (Red) | 1 | 1 | 0 | 0 |
| 1.01 | Bespin | Linux (Gold) | −1 | 0 | 2 | 1 |

Both Linux joins to 1.0 returned checksum `0xb6ade2c1` with seed `0x2f725ee4`. The 1.01 match returned `0xacaf3225` with seed `0x967f2cfc`. The Windows host acknowledged the Linux player's chat on all three joins. Both machines showed Red +1 and Gold −1 on Bespin.

## Identify the test inputs

| Input | SHA-256 |
| --- | --- |
| CD 1.0 JK.EXE | `fc6d3e798da1ca940232afef217cd701d280b0f2f55907b398071e7807db548c` |
| JK.EXE from the official 1.01 update | `4509cd690634ba20e132bd16e713f91e144b17e2beaaad5e678f1ddb189b51d9` |
| CD dplayx.dll | `d31af8884552fd839661df03b16c0205d35ecdc610e278c2c12c616f28f38924` |
| CD dpwsockx.dll | `35ab9668eb501642bb2551a22dbd84a76f97d24a7fcc5ff8b8806af5fb52cd17` |
| CD dplaysvr.exe | `836862ad78fb9a0eaf6c91aa85890abf92257e256533e55ec7088c7820f3b357` |
| JK1MP.GOB | `27a4b3642e0965753232f35b1e8e846c91df1eca1da77398b5efda66ca369a2e` |

These hashes identify the local test inputs. Microsoft and LucasArts files, packet captures and saved characters are not distributed here.

## Scope of the result

The Windows game update and the installed DirectPlay version are independent. The 1.01 update notes describe joystick fixes and multiplayer compatibility with 1.0. The two builds returned the same checksum in the three-player test. For a different build, record the loaded provider as well as the executable. For example, the [Quadranscentennial Edition](https://forums.massassi.net/Editing_Forums/Jedi_Knight_and_Mysteries_of_the_Sith_Editing_Forum/thread_68242_page_1.html) supplies its own DirectPlay components. That combination needs a separate run.

On this Windows 11 installation, the system excluded TCP ports 2272–2871, including the later provider's usual listener range. A Microsoft API test with that provider failed before discovery. The cause was not isolated. The CD provider used dynamic ports, and temporary inbound rules covered only the test executables and the Windows–Linux virtual network.

## Testing the newer Windows provider separately

The [Windows Server 2022 and 2025 comparison](https://github.com/CodaLilitari/OpenJedaii/actions/runs/52613629029) used the installed Microsoft DirectPlay component and the [standalone examples](../README.md#try-it-without-a-game). On each system a 32-bit `IDirectPlay3A` program and a 64-bit OpenDPlay program took turns hosting on loopback. Each side received ten broadcasts and ten directed replies in each session.

| System | Microsoft dplayx.dll | Microsoft dpwsockx.dll |
| --- | --- | --- |
| Windows Server 2022 | 10.0.20348.1 | 10.0.20348.1 |
| Windows Server 2025 | 10.0.26100.32860 | 10.0.26100.1 |

This establishes native Microsoft API interoperability with newer providers. Running the retail game with the Windows 11 system provider remains a separate check. Other game patches, MotS, co-op and native macOS gameplay are outside these results.
