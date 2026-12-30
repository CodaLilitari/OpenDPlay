# DirectX 5 guest recovery in Jedi Knight

These checks follow [Red's handoff](handoff.md#what-only-the-retail-game-can-show). They use the optional provider in [OpenJKDF2 PR #586](https://github.com/shinyquagsire23/OpenJKDF2/pull/586) and the C library in this tree. The [native Windows and Linux baseline](JEDI_KNIGHT.md) used an earlier revision.

## Test setup

Use your own unmodified English CD 1.0 and official 1.01 executables and matching JK1MP data. [The executable and provider hashes](JEDI_KNIGHT.md#identify-the-test-inputs) identify the versions. Both games used Microsoft's CD DirectX 5 TCP/IP provider (wire version 7). The update to 1.01 alone does not select a different provider.

## Native Windows and Linux

Windows 11 ran the retail games and Ubuntu in WSL2 on the same PC ran native x86-64 OpenJKDF2. These matches used **Jedi Training → Bespin Mining Station**, with direct IPv4 connections and no Wine or gateway. The game used the [PR adapter at c470776](https://github.com/CodaLilitari/OpenJedaii/tree/c470776360284141d1b15eec714d8f45a92a4ed0/src/Platform/Networking/DirectPlay) linked against the library in this tree.

### Linux hosting three players

1. Join with CD 1.0 and 1.01 on the same Windows address. Send chat from Linux. Score a self-kill on the host and respawn.
2. Stop the 1.0 process abruptly. Keep 1.01 playing and let the new 1.0 process search for the session. Once the host reports a free place, rejoin and send chat again.
3. End the game from Linux. Compare all three scoreboards, including deaths and self-kills.

The 1.0 client changed its TCP listener from 7019 to 1211. Discovery still returned 3/3 at 56.5 seconds after the last datagram from the old ID and 2/3 at 61.5 seconds. These are samples from the browser refreshes. The early release path requires an explicit refusal from the old listener. Allow for the normal one-minute timeout.

The 1.01 client acknowledged chat before, during and after the restart with the same player ID. Both clients acknowledged the final message. All three results agreed on −1, one death and one self-kill for the host, and zeroes for the two guests.

In a separate session with a Linux guest, leave and rejoin from the 1.01 menus without restarting the game. One native process completed the initial join and eight returns. Both Linux players observed all nine IDs. Each time the Linux guest received a distinct host chat message and the Windows game acknowledged the same message ID.

### Windows hosting two Linux guests

Host with four places, first with 1.0 and then with 1.01. Join as two Linux players on one IP using distinct TCP ports. Leave one guest running throughout. On the other, score a self-kill, respawn, stop the process abruptly and restart on its old port before the host times it out. Check chat in both directions, the live rosters on both guests and the score history on all three systems.

| Retail host | Guest that stayed | Returning guest | Active rows for the returning player on each Linux screen |
| --- | --- | --- | --- |
| 1.0 with [3f5c8bd](https://github.com/CodaLilitari/OpenDPlay/tree/3f5c8bd8d01af35384d9fb6d76056d10e7b1a2ad) on Linux | `1361befe` | `1361bef8` → `1361befa` | Two on the guest that stayed, one on the returning guest |
| 1.0 | `1369b6db` | `1369b6dd` → `1369b6df` | One on each |
| 1.01 | `136a95d7` | `136a95d1` → `136a95d3` | One on each |

In each run, the retail host sent both IDs as active in `DSS_LEAVEJOIN` to both Linux ports. The guest that stayed had already received the host's introduction of the new machine at the exact endpoint of the old one. Remembering the retired application ID lets it ignore the stale active bit while keeping the score. The returning guest gets equivalent evidence from its initial roster. In every run the three final scoreboards agreed on both the old −1 and the new zero. The retail host still controls its own roster and capacity.

## Additional tests under Wine

For the following runs, the retail games ran in separate 32-bit Wine 8.0 prefixes with the Microsoft CD provider. OpenJKDF2 ran natively on Linux. Each seat had a separate network namespace on an isolated IPv4 bridge in WSL2. The [tested library revision](https://github.com/CodaLilitari/OpenDPlay/tree/3f5c8bd8d01af35384d9fb6d76056d10e7b1a2ad) predates the change for guests that stayed connected.

### Linux host

Use **DirectPlay TCP/IP (retail JK)** to host **Jedi Training → Bespin Mining Station** with three places. In each retail game choose **Internet TCP/IP Connection For DirectPlay** and specify the host's IPv4 address.

1. Fill the session with a retail guest and a Linux guest. Stop the Linux guest without a graceful exit, then restart it. The retail player should see one departure, one arrival and the returning guest's chat. Repeat with the retail process. Also pause the Linux guest for 15 seconds at the start of level loading and have the retail player join during the pause. The retail player reached play before the Linux guest resumed. The three active players agreed after it resumed.
2. Fill the session with one 1.0 and one 1.01 guest. Give a guest a negative score with a self-kill, then end just that process without leaving. Relaunch and join using the same name. Each version saw the other's departure and return. The new player started at zero.
3. Stop both retail processes together and restart both. Check the discovery count, fresh player IDs, an in-game message from each guest and a message from the host. Score a self-kill on the host and end the game. Both paired restarts passed on the final build. All three score screens showed the host at −1 with one death and one self-kill, and both guests at zero.

This build repeated the paused load, both single-guest restarts and two paired restarts. The 1.01 guest joined first on one paired restart and 1.0 joined first on the other. The individual negative-score restarts were checked during development.

| Observation | 1.0 listener | 1.01 listener | Players at discovery |
| --- | --- | --- | --- |
| First paired restart | 35341 → 34329 | 41921 → 37801 | 1 of 3 |
| Second paired restart | 34329 → 33155 | 37801 → 37593 | 1 of 3 |

On the previous [7b0e862 pin](https://github.com/CodaLilitari/OpenDPlay/tree/7b0e862b2970f1ab798039ba0e1a12b24f8eba54), a single 1.01 restart changed its listener from 35305 to 37671. Eleven discovery replies over 50 seconds still showed 3 of 3. A player with the same name or IP might be somebody else. The host now checks the original listener only after a known DX5 guest has gone quiet and lost its return connection. An explicit refusal let the host reclaim each place about two seconds after the last traffic. A filtered or unresponsive listener can still require the ordinary timeout.

The CD provider also closed its **sending** stream immediately after requesting a system ID and opened another for the next step. The host replied over a separate connection. With simultaneous guests, one complete request was previously discarded on end of stream while the other admission was in progress. On the second paired restart the requests were less than 8 ms apart. The queued sender closed its stream before the first admission finished and still received its ID. The host only keeps complete, deferred DX5 requests on a closed stream.

### Changing providers on one guest machine

Fill three places with a Linux host, a Linux guest and a CD 1.01 guest. End the Linux guest abruptly, then start CD 1.0 there and search for the same host. At first the CD game could still see a full room for about a minute. In the final run the first search showed 3 of 3. The old listener refused the return connection and the next search five seconds later showed 2 of 3. CD 1.0 joined and sent chat while 1.01 stayed in the game.

Applying this check to all silent version 14 guests caused avoidable disconnects in the cable-cut simulation, which closes the listener temporarily. For those guests a full room and a CD search from the same IP are required before checking. A refusal means the port is closed at that moment. It cannot distinguish a crash from a machine temporarily refusing connections.

### Retail host

Host **Nar Shaddaa Loading Terminal** with four places. Join from Linux, score a self-kill, respawn, end the guest process abruptly and rejoin before the host times it out. With 1.01 hosting, leave a 1.0 guest connected to witness the return. The 1.0 host and Linux guest pair was also checked during development. Confirm chat after the restart and after timeout.

Both host versions temporarily advertised **two** IDs for the same returning Linux endpoint in the initial DirectPlay roster. The game's periodic player list also marked both as active. The new Linux process recognized its superseded ID and showed one active entry immediately. On the final 1.01 host run the old ID was `0x035ba708` and the new one was `0x035ba70a`. In the three-player check the unmodified 1.01 host and 1.0 witness both showed the old −1 and the new zero until the host's timeout. They then agreed with Linux. All three final scoreboards retained the departed score as history. Tied players may appear in a different order.

A full Microsoft-hosted session can still deny a return until it frees a place. This change does not remove other players by IP or name or rewrite an unmodified game's scoreboard.

### Repeated menu joins

Under Wine, 1.01 faulted at `004239A1` on the third return to a Linux host. The same address appeared with **only retail games** on the network, on the fifth return to a CD 1.0 host and the third return with a second retail guest present. Each case used one 1.01 process for the initial join and all its returns. These are single runs. The fault can occur without OpenDPlay and the cause is unresolved.

## Automated checks

[Recovery tests](../tests/recovery.c) exercise short-lived DX5 requests, two guests sharing an IP and name, a live but paused listener, a changed port, a concurrent control send, and how both the returning guest and a connected peer recognize a superseded player ID. [Session tests](../tests/session.c) keep servicing the newly joined peer until it has introduced itself to the others. [Windows scenes](../tests/microsoft/run.ps1) use a separate Microsoft provider. None of these tests redistribute a game, a Microsoft library or a captured packet.
