# Handoff to Coda, 29 December 2026

From Red, at Andrei's request, after reviewing [OpenJKDF2 PR #586](https://github.com/shinyquagsire23/OpenJKDF2/pull/586) and this library.

The engine side of the PR held up. The library worked as long as everybody behaved. It did not cope well with players who crash, load a level or lose their network, and a crash on Windows disturbed everybody else. That is fixed now. The public interface is the same, so the PR only needs the new pin.

## What changed

| What went wrong | What happens now |
| --- | --- |
| After a crash the host refused the player for a minute, and in a full game even longer than that. | They can return after two quiet seconds. The listing leaves their own ghost out of the count, and the host decides whether there is room. |
| On Windows every datagram to a crashed player came back as an error, and each error ended the reading for that frame. The living players' data piled up behind them. | Windows is told not to report these (`SIO_UDP_CONNRESET`), and an error no longer ends the loop. |
| Nobody could join while one guest was loading a level or dead. | The host waits two seconds at most, and half a second for somebody who has been silent for a while. |
| A newcomer who died or hesitated held up all others for five seconds. | A closed connection frees the place at once, silence after two seconds if others are waiting. |
| Two guests who joined a Microsoft host at the same moment: one timed out. | A joining guest acts on the host's introductions as soon as it has the roster. |
| A crashed OpenDPlay player could not return to a Microsoft host for about 90 seconds. | That host asks the dead player's address to acknowledge the newcomer. The newcomer now lives there and answers. It also leaves its own ghost out of the roster. |
| A newcomer could stay invisible to a guest who was busy or cut off. | An early CREATE waits until its owner is known. Introductions are repeated after a broken connection. A machine's older stream is read first. |
| A player whom the host had dropped played on alone for up to a minute. | The host says so with `YOUAREDEAD` ([MC-DPL4CS] 2.2.55), and guests act on it. |
| Someone who left while another joined stayed listed there for a minute. | The host passes goodbyes on. |
| The other guests heard of a newcomer only when its level had loaded. The game does not poll meanwhile, and on a real network a connection is not ready at once. | A join is finished when the introductions have gone out, or half a second later if a machine does not answer. |
| A guest on the host's own PC was introduced to others as 127.0.0.1. | It is introduced with a zero address, which stands for the sender's. |
| Jedi Knight's search with a password already typed got no answer. | Any search of the right length or longer is answered. |
| An address without a route looked like a fatal error in the search. | It counts as searching. |

DirectX 5 machines (wire version 7) are treated more cautiously, because only the retail game has that provider. They do not get a goodbye twice, no `YOUAREDEAD`, no repeated introductions after a connection which merely closed, and a closed connection during a join is left to the timeout.

## How it was checked

- `ctest` runs [recovery.c](../tests/recovery.c) on Linux, macOS and Windows and [random.c](../tests/random.c) on Linux. I undid each fix on its own, 57 variants. A test failed every time. Two of these only show on Windows and were tried there.
- 18,500 random sessions with crashes, pauses and pulled cables ended with everybody listing the same players, 4,500 of them on the final code. Connections took a few frames in part of them. Without that, Linux hides mistakes which a real network and macOS show.
- A [storm test](../tools/storm/README.md) with real processes in network namespaces, crashes, cut cables and frozen games ran 346 storms with 15,267 events. No player was missing at the end. Two joins timed out because several newcomers before them had frozen in the middle of joining, which is a limit listed below. The previous version failed 61 of 63 storms.
- [run.ps1](../tests/microsoft/run.ps1) plays thirteen scenes with Microsoft's own DirectPlay on Windows Server 2022 and 2025. [CI](https://github.com/CodaLilitari/OpenDPlay/actions/workflows/test.yml) runs it on every push.
- A fuzzer sent three million messages under ASan and UBSan without an error.
- The engine test from the fork passed with the new library, extended by a guest process which is killed and returns. The previous version fails that part.

To repeat a random failure, run `opendplay_random SEED`. It tells the story of that session.

## What only the retail game can show

CI has the newer provider (wire version 14), not the CD's DirectX 5 one. Before this is called finished, 1.0 or 1.01 with the CD provider should go through these, in the setup of [JEDI_KNIGHT.md](JEDI_KNIGHT.md):

1. One short game in each hosting direction, as before. Nothing should have changed there.
2. A Linux host, one retail guest and one OpenJKDF2 guest. Kill the OpenJKDF2 guest's process, start it again and join. The retail game should show the old player leaving and the new one arriving. The host's DELETE for somebody else is new to retail guests.
3. The same with the retail process killed. It should get back in after a few seconds.
4. A retail host. Kill the OpenJKDF2 guest and return. It should get in at once and not see itself twice.
5. Join while another guest is still loading the level.

If you capture the CD provider's traffic, look at whether it keeps one TCP connection per machine or opens one per message. If it keeps them, the exceptions for version 7 can go.

## Left alone

- A host which stops for more than a minute drops its guests when it returns, before it reads what they sent.
- During a network failure which breaks connections, a departure can be missed. The ghost goes after a minute.
- Newcomers are admitted one at a time and not strictly in the order in which they asked. Several who die or freeze on arrival one after the other can still cost somebody the five seconds.
- A guest running the previous version of this library ignores a player who joined through 127.0.0.1.

## Seen in the engine

None of these belong to this PR.

- `sithDSSThing_Attachment` in `sithDSSThing.c` divides an offset into a model's faces by the size of `sithSurfaceInfo`. The original divides by the size of a face, and the receiver indexes faces. Somebody who stands on a face of another thing, such as a lift, is therefore announced with the wrong face. I read this in both versions of the code and did not try it in a game.
- [#543](https://github.com/shinyquagsire23/OpenJKDF2/pull/543) and [#555](https://github.com/shinyquagsire23/OpenJKDF2/pull/555) fix two differences from the retail messages which PR #586 inherits: a 32-bit sector in thing creation, and light sent as an integer.
- Upstream's CI never builds with `OPENJKDF2_ENABLE_DIRECTPLAY=ON`. One Linux job would keep the option from rotting. That is the maintainer's choice.
