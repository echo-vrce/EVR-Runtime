# features/queue: the matchmaker queue and the FIND MATCH bar's times

On by default; off with `evr-off-queue`. PC: `runtime/src/menu/queue_pc.cpp`. All addresses READ in the original `libr15.so`; tests with stand-ins
(`tests/`, arm64 emulator). Not tried on a headset.

| PC | Quest |
|---|---|
| Three tests let only account platforms 4 and 5 into the queue; opened | nothing to do: `CR15NetMatchmakerQueues::Mode` accepts 4 and 5, and Quest players are `OVR-ORG` (4) |
| The queue's address `https://graph.oculus.com` becomes the config's `apiservice_host` | the same, in the hooked `CSysHttp::CreateConnection`, for the queue's own string only |
| No access token: an empty one instead of a crash | the same, when the token global is missing; only the queue's Join, Heartbeat and Leave read it |
| Estimate and position also outside the menu's lobby | the `b.ne` after `cmp w8, #3` in both getters is a `nop` |
| "Estimated" shows the queue's estimate when the average is 0 | hook on `MatchmakerAverageElapsedTime` |
| The timer counts from the game's own start without a party | hook on `CR15NetPartyIntExpression`, key `mm\|starttime` |
| "1ST IN LINE" opens in every search, not only the first (`queue_again.h`) | the same, hook on `CR15NetMatchmakerQueues::SwitchToQueueForMatchType` |

Without the switch the queue still runs when the server turns it on, but it asks the address in the library: Oculus' in the original.
