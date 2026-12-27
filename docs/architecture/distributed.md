# Distributed simulation and authority

## Authority model

Each world has one global coordinator for an epoch. The coordinator serializes
membership changes, inventory transactions, and world modifications into a
hash-chained sequence. Every admitted player receives these changes.

The coordinator assigns occupied regions to regional coordinators. A connected
member who contributes computation and is located in a region is preferred;
otherwise the global coordinator manages that region. Regional coordinators
validate placement, removal, digging, collecting, and block ownership changes
in their regions. The global coordinator revalidates each approved action before
committing it, preserving global inventory and ownership constraints.

If a regional coordinator disconnects or fails to respond within one second,
the global coordinator validates the pending action itself. Regional leases
last 30 seconds and are renewed periodically.

## Replication

Every connected player keeps the current world in memory. A player writes a
persistent replica only after enabling storage contribution and providing a
replica directory. Disabling storage contribution closes and deletes that
player's replica.

The world's replication setting is stored as metadata. The current implementation
sends world changes to all connected players, which also allows any remaining
eligible member to continue the world after a failure.

## Host migration

When the coordinator leaves gracefully, it selects a successor and sends a
handoff message to connected players.

If the coordinator stops responding, connections time out after four seconds.
Surviving players connect to known members and exchange their epoch, sequence,
and history hash. The preferred candidate is a surviving active coordinator,
followed by the candidate with the newest epoch and sequence. Role, storage
contribution, and identity break remaining ties.

The candidate requests votes. In quorum mode, it needs votes from a majority of
eligible members. Without quorum mode, it needs votes from a majority of reachable
eligible nodes. Visitors cannot become coordinators.

A returning coordinator probes known members and can join a newer coordinator.
If histories diverged, the previous local state is retained and can be exported
with `og_session_export_conflict`.

## Partitions

Quorum mode is disabled by default so that a remaining player can continue a
two-player world. The owner can enable it with `og_session_set_quorum`.

With quorum mode enabled:

- The coordinator accepts changes only while a majority of eligible members is
  connected.
- Further actions wait until a majority acknowledges the preceding change.
- A minority partition becomes read-only.

Quorum counts all eligible members, including offline members. If too many
members are permanently absent, the world remains read-only until enough members
return.

Without quorum mode, separate partitions may both continue. Reconnection resolves
the conflict by selecting one history; changes from the other history are not
merged automatically.

## Distributed terrain generation

`og_session_terrain` returns a cached verified chunk or schedules generation.
Each session starts at most four local worker threads. Local generation for the
player's own game does not require enabling contribution.

Contributing computation to other players is disabled by default. A contributing
player advertises its capacity, and the scheduler selects workers according to
latency, load, previous failures, advertised CPU share, and location in the world.
Only predefined terrain-generation tasks are accepted.

A task has a deadline. If a worker disconnects, refuses, or times out, the task
is reassigned or generated locally. Cancellation discards pending results.
Duplicate requests and stale results are ignored.

When two workers are available, the scheduler requests two independent results
and compares them. Matching results are accepted, with random local audits.
If only one worker is available, or results disagree, a local worker recomputes
the chunk to verify it. Consequently, distributing work to a single worker does
not necessarily reduce the requesting player's CPU usage.

## Limitations

If every player leaves, the world stops until a player with sufficient saved
state returns. The implementation supports at most 32 world members.
