#!/bin/bash
# Check with real router software that a friend in another home can join. Needs Linux,
# root, iproute2, nftables, and miniupnpd-nftables. Everything happens in network
# namespaces, so neither this computer's network nor its router takes part.
#
#   host, brother - router1 - street - router2 - friend
#
# Both homes use the same addresses, as most real ones do.
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 || $EUID != 0 ]]; then
    echo 'Usage, as root: check-internet.sh game new-directory [older-game]' >&2
    exit 2
fi
game=$(realpath "$1")
older=${3:+$(realpath "$3")}
mkdir "$2"
work=$(realpath "$2")
places='host brother router1 provider street router2 friend'
programs=()
failures=0
number=0

in_place() { ip netns exec "og-$1" "${@:2}"; }

clean() {
    local program place
    for program in "${programs[@]}"; do
        kill "$program" 2> /dev/null || true
        wait "$program" 2> /dev/null || true
    done
    programs=()
    for place in $places; do ip netns del "og-$place" 2> /dev/null || true; done
}
trap clean EXIT

# cable place interface place interface
cable() {
    ip link add "$2" netns "og-$1" type veth peer name "$4" netns "og-$3"
    in_place "$1" ip link set "$2" up
    in_place "$3" ip link set "$4" up
}

# bridge place interface address
bridge() {
    in_place "$1" ip link add "$2" type bridge
    in_place "$1" ip address add "$3" dev "$2"
    in_place "$1" ip link set "$2" up
}

# computer place address router
computer() {
    cable "$1" home "$3" "$1"
    in_place "$3" ip link set "$1" master lan
    in_place "$1" ip address add "$2/24" dev home
    in_place "$1" ip route add default via 192.168.1.1
}

# A home router lets everything out, but only answers in.
router() {
    in_place "$1" sysctl -q net.ipv4.ip_forward=1
    in_place "$1" nft -f - <<'RULES'
table inet filter {
    chain miniupnpd { }
    chain prerouting_miniupnpd { }
    chain postrouting_miniupnpd { }
    chain input {
        type filter hook input priority 0; policy drop;
        iifname { "lo", "lan" } accept
        ct state established,related accept
    }
    chain forward {
        type filter hook forward priority 0; policy drop;
        iifname "lan" oifname "wan" accept
        ct state established,related accept
        iifname "wan" oifname "lan" jump miniupnpd
    }
    chain prerouting {
        type nat hook prerouting priority -100;
        iifname "wan" jump prerouting_miniupnpd
    }
    chain postrouting {
        type nat hook postrouting priority 100;
        oifname "wan" jump postrouting_miniupnpd
        oifname "wan" masquerade
    }
}
RULES
}

# build own|shared: whether the first home has an internet address of its own
build() {
    local place
    for place in $places; do
        ip netns add "og-$place"
        in_place "$place" ip link set lo up
    done
    bridge street street 11.0.0.3/24
    bridge router1 lan 192.168.1.1/24
    bridge router2 lan 192.168.1.1/24
    computer host 192.168.1.2 router1
    computer brother 192.168.1.3 router1
    computer friend 192.168.1.2 router2
    cable router2 wan street house2
    in_place router2 ip address add 11.0.0.2/24 dev wan
    if [[ $1 == own ]]; then
        cable router1 wan street house1
        in_place router1 ip address add 11.0.0.1/24 dev wan
    else
        # The provider shares one address among its customers.
        cable router1 wan provider lan
        cable provider wan street house1
        in_place router1 ip address add 100.64.0.2/24 dev wan
        in_place router1 ip route add default via 100.64.0.1
        in_place provider ip address add 100.64.0.1/24 dev lan
        in_place provider ip address add 11.0.0.1/24 dev wan
        router provider
    fi
    in_place street ip link set house1 master street
    in_place street ip link set house2 master street
    router router1
    router router2
}

# start_router upnp pmp
start_router() {
    cat > "$work/router$number.conf" <<SETTINGS
ext_ifname=wan
listening_ip=lan
enable_upnp=$1
enable_pcp_pmp=$2
secure_mode=yes
uuid=6a8f0a7e-0000-4000-8000-000000000001
allow 1024-65535 192.168.1.0/24 1024-65535
deny 0-65535 0.0.0.0/0 0-65535
SETTINGS
    in_place router1 miniupnpd -d -f "$work/router$number.conf" -P "$work/router$number.pid" \
        > "$work/router$number.txt" 2>&1 &
    programs+=($!)
    sleep 1
}

entries() { in_place router1 nft list chain inet filter prerouting_miniupnpd | grep -c dnat || true; }

# start_host place world game options...
start_host() {
    local file=$work/$2$number
    in_place "$1" "$3" --data-dir "$file" --no-updates --dedicated --create "$2" --seed 42 \
        --print-invite "${@:4}" > "$file.invitation" 2> "$file.txt" &
    host=$!
    programs+=("$host")
    for ((i = 0; i < 200; i++)); do
        if [[ -s $file.invitation ]] || ! kill -0 "$host" 2> /dev/null; then break; fi
        sleep 0.1
    done
}

# joins place world game: whether the player sees the world
joins() {
    in_place "$1" "$3" --data-dir "$work/$1$number" --no-updates --headless \
        --join "$(head -1 "$work/$2$number.invitation")" --screenshot "$work/$1$number.bmp" \
        > "$work/$1$number.txt" 2>&1
}

report() {
    local verdict=ok
    if [[ $2 != "$3" ]]; then
        verdict="WRONG, expected $3"
        failures=$((failures + 1))
    fi
    printf '%2d  %-58s %-8s %-14s %s\n' "$number" "$1" "$2" "${4:-}" "$verdict"
}

# begin own|shared upnp pmp
begin() {
    number=$((number + 1))
    build "$1"
    if [[ $2$3 != nono ]]; then start_router "$2" "$3"; fi
}

# finish text expected player game [entries that stay]
finish() {
    local result=fails start=$EPOCHREALTIME open
    if joins "$3" Meadow "$4"; then result=joins; fi
    open=$(entries)
    report "$1" "$result" "$2" "$(awk "BEGIN { printf \"%.1f s\", $EPOCHREALTIME - $start }")"
    kill "$host"
    wait "$host" || true
    if ((open)); then report '  ports open after the game' "$(entries)" "${5:-0}" "$open before"; fi
    clean
}

begin own yes yes
start_host host Meadow "$game"
finish 'Router with NAT-PMP and UPnP' joins friend "$game"

begin own no yes
start_host host Meadow "$game"
finish 'Router with NAT-PMP only' joins friend "$game"

begin own yes no
start_host host Meadow "$game"
finish 'Router with UPnP only' joins friend "$game"

begin own yes yes
start_host host Meadow "$game"
finish 'Player in the same home' joins brother "$game"

begin own yes yes
in_place street tc qdisc add dev house1 root netem delay 60ms 15ms loss 1%
in_place street tc qdisc add dev house2 root netem delay 60ms 15ms loss 1%
start_host host Meadow "$game"
finish 'Friend on another continent, some packets lost' joins friend "$game"

begin own yes yes
start_host friend Garden "$game"
start_host host Meadow "$game"
finish 'Friend whose computer hosts another world itself' joins friend "$game"

begin own no yes
start_host brother Garden "$game"
start_host host Meadow "$game"
finish 'Two hosts in one home, NAT-PMP' joins friend "$game" 1

begin own yes no
start_host brother Garden "$game"
start_host host Meadow "$game"
finish 'Two hosts in one home, UPnP' joins friend "$game" 1

begin own no no
in_place router1 nft add rule inet filter prerouting iifname wan udp dport 27840 dnat ip to 192.168.1.2
in_place router1 nft add rule inet filter forward iifname wan udp dport 27840 accept
start_host host Meadow "$game" --internet-address 11.0.0.1
finish 'Port forwarded by hand' joins friend "$game"

begin own no no
start_host host Meadow "$game"
finish 'Router that does not help' fails friend "$game"

begin shared yes yes
start_host host Meadow "$game"
finish 'Provider that shares its address' fails friend "$game"

begin shared yes yes
in_place street "$game" --data-dir "$work/relay" --relay-server --port 27842 > "$work/relay.txt" 2>&1 &
programs+=($!)
sleep 1
start_host host Meadow "$game" --relay 11.0.0.3:27842
finish 'Provider that shares its address, with a relay' joins friend "$game"

if [[ -n $older ]]; then
    begin own yes yes
    start_host host Meadow "$older"
    finish 'Version of the game that does not ask the router' fails friend "$older"
fi

if ((failures)); then
    echo "$failures results were wrong"
    exit 1
fi
echo 'Everything went as expected'
