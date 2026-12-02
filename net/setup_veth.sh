#!/usr/bin/env bash
set -euo pipefail

# SPEC v4 §4 (Mode B): Create netns ns_tx, veth_tx (10.10.0.1/24) <-> veth_rx (10.10.0.2/24),
# pin veth_rx RPS strictly to CPU 0 (rps_cpus = 1), disable GRO/LRO/GSO/TSO for predictable SoftIRQ work.
# 넷네임스페이스, veth pair, RPS pinning, GRO/LRO/GSO/TSO 비활성화, ARP 고정 등 설정. IRQ 부하 폭격용 설정

if [[ "${EUID}" -ne 0 ]]; then
    echo "FATAL: setup_veth.sh must be run as root (sudo bash net/setup_veth.sh)" >&2
    exit 1
fi

# Clean any leftover state first (idempotent)
ip netns del ns_tx 2>/dev/null || true
ip link del veth_rx 2>/dev/null || true

# 1) Create namespace and veth pair
ip netns add ns_tx
ip link add veth_rx type veth peer name veth_tx
ip link set veth_tx netns ns_tx

# 2) Assign IPs and bring links up
ip addr add 10.10.0.2/24 dev veth_rx
ip link set veth_rx up

ip netns exec ns_tx ip link set lo up
ip netns exec ns_tx ip addr add 10.10.0.1/24 dev veth_tx
ip netns exec ns_tx ip link set veth_tx up

# 3) Disable coalescing offloads so each UDP packet drives predictable per-packet SoftIRQ work
ethtool -K veth_rx gro off lro off gso off tso off 2>/dev/null || true
ip netns exec ns_tx ethtool -K veth_tx gro off lro off gso off tso off 2>/dev/null || true

# 4) Pin veth_rx RPS strictly to CPU 0 (bitmask 1 = CPU 0)
RPS_FILE="/sys/class/net/veth_rx/queues/rx-0/rps_cpus"
if [[ ! -w "${RPS_FILE}" ]]; then
    echo "FATAL: RPS control file not found or not writable: ${RPS_FILE}" >&2
    exit 1
fi
echo 1 > "${RPS_FILE}"

# Ensure pure RPS (no RFS steering away from CPU 0)
if [[ -w "/sys/class/net/veth_rx/queues/rx-0/rps_flow_cnt" ]]; then
    echo 0 > /sys/class/net/veth_rx/queues/rx-0/rps_flow_cnt
fi

# Ensure backlog queue does not drop bursts prematurely
sysctl -w net.core.netdev_max_backlog=16384 >/dev/null

# 5) Populate static ARP entries so the first burst never stalls on ARP resolution
MAC_RX="$(cat /sys/class/net/veth_rx/address)"
MAC_TX="$(ip netns exec ns_tx cat /sys/class/net/veth_tx/address)"
ip neigh replace 10.10.0.1 lladdr "${MAC_TX}" dev veth_rx nud permanent
ip netns exec ns_tx ip neigh replace 10.10.0.2 lladdr "${MAC_RX}" dev veth_tx nud permanent

# 6) Sanity check connectivity
ip netns exec ns_tx ping -c 1 -W 1 10.10.0.2 >/dev/null

echo "[setup_veth] OK: ns_tx(veth_tx 10.10.0.1) <-> root(veth_rx 10.10.0.2), rps_cpus=$(cat "${RPS_FILE}")"
