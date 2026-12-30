# Storms on a virtual LAN

One host, seven guest PCs and one guest on the host's own PC through 127.0.0.1. Each PC is a network namespace on a private bridge, each player a process of its own. Players join, leave, are killed, freeze and lose their cable. At the end the script compares what every player knows, checks that everybody hears everybody, and looks for joins which failed without a good reason.

It needs Linux, root, `iproute2`, Python 3 and a C compiler with ASan and UBSan. It creates namespaces named `odp-*` and removes them again.

```sh
./build.sh now                          # this checkout
OLD=1 ./build.sh before ~/OpenDPlay-old # another one to compare with. OLD=1 for versions before 206be4f
python3 storm.py replay cases/*.txt --version now
python3 storm.py run --version now --seed 1 --minutes 10 --profile mix
python3 storm.py summary logs/results-now-*.jsonl
```

Choose an unused `--arena` number. The runner refuses an arena that is still in use and removes only the namespaces and temporary files it created. The profiles are `mix` for everything, `nocable` without pulled cables, `slots` with fewer places than players, and `long`, which waits until dead players have timed out and then allows no ghosts.

A storm with a fault leaves its schedule and complete log in `logs`. `storm.py replay FILE -v` repeats it and `storm.py minimise FILE` shortens it. The seed fixes the schedule, not the timing, so a rare fault may need several attempts.

One known limit shows up now and then as `join-failed code=TIMEOUT` with `frozen` or `crashed` in the doorway. Newcomers are admitted one at a time, and several who freeze or die in the middle of joining can use up the five seconds of the next one.

## Cases

Shortened schedules of faults which this test found. All of them pass now. This is what they did in version 235d138:

| Case | Before |
| --- | --- |
| [join-while-unplugged](cases/join-while-unplugged.txt) | Nobody could join while one guest's cable was out |
| [host-unplugged-local-guest](cases/host-unplugged-local-guest.txt) | The same for the guest on the host's PC while the host's cable was out |
| [crash-and-return-unplugged](cases/crash-and-return-unplugged.txt) | Neither a new guest nor the one who had crashed could join |
| [crash-while-joining](cases/crash-while-joining.txt), [cancel-while-joining](cases/cancel-while-joining.txt) | The next guest timed out |
| [guest-list-full](cases/guest-list-full.txt) | A guest who had missed a goodbye ignored the newcomer who took that place |
| [return-to-full-game](cases/return-to-full-game.txt) | A crashed player was refused because their own ghost had the last place |

[leave-during-join](cases/leave-during-join.txt) worked in that version. It broke in a draft of the fix, which let others in while somebody was joining, and it is here so that it does not break again.
