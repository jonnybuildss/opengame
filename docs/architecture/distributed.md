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
and history hash. They follow an active coordinator, preferably the one they were
connected to. Without one, the preferred candidate has the newest epoch and
sequence. Role, storage contribution, and identity break remaining ties.

The candidate requests votes. In quorum mode, it needs votes from a majority of
eligible members. Without quorum mode, it needs votes from a majority of reachable
eligible nodes. Visitors cannot become coordinators.

## Two coordinators

Two players can run the same world at the same time: when a connection breaks, when
a computer sleeps, or when the owner opens a saved copy while others are playing. A
modified game can also claim to run the world at any time. Therefore a coordinator
does not react to a single message. Every five seconds it contacts all absent
members, and two seconds later it compares what they said. If another coordinator
has a newer version, this one decides which of them goes on:

1. A coordinator that was away joins the others. This applies for two minutes after
   it started to host, woke up, or lost its host and found nobody else, and only
   while nobody plays with it. The time does not start before the computer is online.
2. In quorum mode, a coordinator gives way unless it is connected to a majority.
3. Otherwise the version with more players goes on. Every player states their own
   version over an authenticated connection, so nobody can speak for others. Among
   players who cannot be reached, those count whose connection broke at the same
   moment as that of the other coordinator.
4. With equally many players, the version with the highest role goes on. However, a
   coordinator that is alone gives way when its player has done nothing for a
   minute. This does not apply to headless hosts, on which nobody plays.

Rules 2 to 4 wait until the other coordinator has claimed the same version for
seven seconds, and for another round if somebody has just joined it, because a player
counts only after staying there for four seconds. If this coordinator keeps its version, it raises its epoch above the
other one, which then follows. If the other one insists as well, the two count
differently because they cannot reach the same players, and only the role decides.

Some details protect a running world:

- A player whose claim led to nothing is ignored for a minute, and for twice as long
  each time, until a join between the two succeeds. This does not apply to a
  successor named by the last coordinator, who may not know about it yet. In an election, a coordinator
  that does not let others in gets a second chance first.
- A coordinator that followed another one and is refused goes back to its version.
- A coordinator without other players announces the epoch and sequence that the
  others know, plus the actions of its own player. Its own bookkeeping would
  otherwise make an outdated copy look newer.
- A member who is connected cannot run the world elsewhere.
- Epochs that are more than 100,000 ahead are rejected in statuses, votes, handoffs,
  and world transfers. A coordinator raises its own epoch by at most 1,000 at once.
- Only the owner can give a world away. If a coordinator sends a version in which the
  owner lost the world without having done so, the owner's game rejects it, goes on
  with its own copy, and ignores that player until the world is opened again.

The version that was given up can be exported with `og_session_export_conflict`. If
this player stores the world, it is also kept next to the save.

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
the conflict by selecting one history as described above; changes from the other
history are not merged automatically.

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
