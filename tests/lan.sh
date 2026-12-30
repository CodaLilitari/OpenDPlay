#!/bin/sh
# Two machines on a virtual switch. A guest on the host's own machine joins
# through 127.0.0.1, then one from the other machine. Everybody must hear
# everybody, which the loopback tests cannot show. Needs Linux and root.
# See LICENSE, LICENSE-ADDENDUM.md and NOTICE.
set -eu
peer=${1:?"Usage: $0 PATH_TO_ODP_PEER"}
out=$(mktemp -d)
a="odp-a-$$"
b="odp-b-$$"
cleanup()
{
    kill $(jobs -p) 2>/dev/null || true
    ip netns del "$a" 2>/dev/null || true
    ip netns del "$b" 2>/dev/null || true
    rm -rf "$out"
}
trap cleanup EXIT

ip netns add "$a"
ip netns add "$b"
ip -n "$a" link add eth0 type veth peer name eth0 netns "$b"
ip -n "$a" addr add 192.168.77.1/24 dev eth0
ip -n "$b" addr add 192.168.77.2/24 dev eth0
for ns in "$a" "$b"; do
    ip -n "$ns" link set lo up
    ip -n "$ns" link set eth0 up
done

ip netns exec "$a" "$peer" host >"$out/host" 2>&1 &
sleep 1
ip netns exec "$a" "$peer" 127.0.0.1 >"$out/local" 2>&1 &
local_peer=$!
sleep 2
status=0
ip netns exec "$b" "$peer" 192.168.77.1 >"$out/remote" 2>&1 || status=$?
wait "$local_peer" || status=$?

for who in local remote; do
    heard=$(grep '^Reply from' "$out/$who" | sort -u | wc -l)
    echo "$who guest: $heard of 2 players answered"
    [ "$heard" -eq 2 ] || status=1
done
if [ "$status" -ne 0 ]; then
    tail -n 20 "$out/host" "$out/local" "$out/remote"
fi
exit "$status"
