# DirectX 5 guest recovery in Jedi Knight

These checks follow [Red's handoff](handoff.md#what-only-the-retail-game-can-show). They use the optional provider in [OpenJKDF2 PR #586](https://github.com/shinyquagsire23/OpenJKDF2/pull/586) and the C library in this tree. The [native Windows and Linux baseline](JEDI_KNIGHT.md) used an earlier revision.

## Test setup

Use your own unmodified English CD 1.0 and official 1.01 executables and matching JK1MP data. [The executable and provider hashes](JEDI_KNIGHT.md#identify-the-test-inputs) identify the versions. Both games used Microsoft's CD DirectX 5 TCP/IP provider (wire version 7). The update to 1.01 alone does not select a different provider.

For the recovery runs, the retail games ran in separate 32-bit Wine 8.0 prefixes with the Microsoft CD provider. OpenJKDF2 ran as a native Linux x86-64 program. Each seat had a separate network namespace on an isolated IPv4 bridge in WSL2. There was no relay. The times below describe this setup. Windows firewall behavior, real network outages and Mac gameplay need their own checks.

## Linux host

Use **DirectPlay TCP/IP (retail JK)** to host **Jedi Training → Bespin Mining Station** with three places. In each retail game choose **Internet TCP/IP Connection For DirectPlay** and specify the host's IPv4 address.

1. Fill the session with a retail guest and a Linux guest. Stop the Linux guest without a graceful exit, then restart it. The retail player should see one departure, one arrival and the returning guest's chat. Repeat with the retail process. Also pause the Linux guest for 15 seconds at the start of level loading and have the retail player join during the pause. The retail player reached play before the Linux guest resumed. The three active players agreed after it resumed.
2. Fill the session with one 1.0 and one 1.01 guest. Give a guest a negative score with a self-kill, then end just that process without leaving. Relaunch and join using the same name. Each version saw the other's departure and return. The new player started at zero.
3. Stop both retail processes together and restart both. Check the discovery count, fresh player IDs, an in-game message from each guest and a message from the host. Score a self-kill on the host and end the game. Both paired restarts passed on the final build. All three score screens showed the host at −1 with one death and one self-kill, and both guests at zero.

The final build repeated the paused load, both single-guest restarts and two paired restarts. The 1.01 guest joined first on one paired restart and 1.0 joined first on the other. The individual negative-score restarts were checked during development.

| Observation | 1.0 listener | 1.01 listener | Players at discovery |
| --- | --- | --- | --- |
| First paired restart | 35341 → 34329 | 41921 → 37801 | 1 of 3 |
| Second paired restart | 34329 → 33155 | 37801 → 37593 | 1 of 3 |

On the previous [7b0e862 pin](https://github.com/CodaLilitari/OpenDPlay/tree/7b0e862b2970f1ab798039ba0e1a12b24f8eba54), a single 1.01 restart changed its listener from 35305 to 37671. Eleven discovery replies over 50 seconds still showed 3 of 3. A player with the same name or IP might be somebody else. The host now checks the original listener only after a known DX5 guest has gone quiet and lost its return connection. An explicit refusal let the host reclaim each place about two seconds after the last traffic. A filtered or unresponsive listener can still require the ordinary timeout.

The CD provider also closed its **sending** stream immediately after requesting a system ID and opened another for the next step. The host replied over a separate connection. With simultaneous guests, one complete request was previously discarded on end of stream while the other admission was in progress. On the second paired restart the requests were less than 8 ms apart. The queued sender closed its stream before the first admission finished and still received its ID. The host only keeps complete, deferred DX5 requests on a closed stream.

### Changing providers on one guest machine

Fill three places with a Linux host, a Linux guest and a CD 1.01 guest. End the Linux guest abruptly, then start CD 1.0 there and search for the same host. At first the CD game could still see a full room for about a minute. In the final run the first search showed 3 of 3. The old listener refused the return connection and the next search five seconds later showed 2 of 3. CD 1.0 joined and sent chat while 1.01 stayed in the game.

Applying this check to all silent version 14 guests caused avoidable disconnects in the cable-cut simulation, which closes the listener temporarily. For those guests a full room and a CD search from the same IP are required before checking. A refusal means the port is closed at that moment. It cannot distinguish a crash from a machine temporarily refusing connections.

## Retail host

Host **Nar Shaddaa Loading Terminal** with four places. Join from Linux, score a self-kill, respawn, end the guest process abruptly and rejoin before the host times it out. With 1.01 hosting, leave a 1.0 guest connected to witness the return. The 1.0 host and Linux guest pair was also checked during development. Confirm chat after the restart and after timeout.

Both host versions temporarily advertised **two** IDs for the same returning Linux endpoint in the initial DirectPlay roster. The game's periodic player list also marked both as active. The new Linux process recognized its superseded ID and showed one active entry immediately. On the final 1.01 host run the old ID was `0x035ba708` and the new one was `0x035ba70a`. In the three-player check the unmodified 1.01 host and 1.0 witness both showed the old −1 and the new zero until the host's timeout. They then agreed with Linux. All three final scoreboards retained the departed score as history. Tied players may appear in a different order.

A full Microsoft-hosted session can still deny a return until it frees a place. This change does not remove other players by IP or name or rewrite an unmodified game's scoreboard.

One 1.01 process under Wine faulted at `004239A1` during an earlier warm join. Later warm joins and the paired restarts completed. The cause is unresolved.

## Automated checks

[Recovery tests](../tests/recovery.c) exercise short-lived DX5 requests, two guests sharing an IP and name, a live but paused listener, a changed port, a concurrent control send, and the returning guest's ID history. [Session tests](../tests/session.c) keep servicing the newly joined peer until it has introduced itself to the others. [Windows scenes](../tests/microsoft/run.ps1) use a separate Microsoft provider. None of these tests redistribute a game, a Microsoft library or a captured packet.
