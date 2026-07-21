# Source semantics

The candidate pane answers a source-specific question. The label is a
correctness property, not decoration.

## Local RPC template

`LOCAL TEMPLATE` or `RPC TEMPLATE` means a fresh `getblocktemplate` response
from the configured Bitcoin Core- or Knots-compatible endpoint. It represents
that endpoint's local policy and current view. It is not necessarily identical
to a connected pool's job.

A future bounded streaming parser can expose the richest candidate metrics:
height, transaction count, weight/fullness, total fees, median fee rate, and a
fee-band raster. Raw transaction hex must be skipped incrementally rather than
buffering the complete response.

The alpha includes typed RPC request/error/capability boundaries and small
synthetic fixtures but does not run live RPC or GBT sessions.

## Pool job

`POOL JOB` means a passive observer received a Stratum V1
`mining.notify`. That is the actual work offered by the configured pool, but it
usually lacks exact transaction count, fullness, and fee distribution.

The observer never hashes, creates shares, or sends `mining.submit`. A changed
previous hash or new job alone proves neither that the pool found a block nor
that any specific worker contributed. Different-origin `client.reconnect` is
rejected by default.

The alpha includes bounded message types, fixtures, job-fingerprint and ckpool
decoder boundaries, and explicit unsupported live adapters.

## Projected block

`PROJECTED` or `PUBLIC PROJECTION` means an aggregate next-block estimate from
a configured mempool-compatible API. It is not a miner template. The alpha
uses only:

```text
GET /api/v1/fees/mempool-blocks
GET /api/v1/blocks
```

Only the first projection and newest confirmed block are retained. No full
mempool, projected transaction list, block transaction list, or
`track-mempool-block` stream is downloaded. Network-specific path prefixes are
derived from the configured base URL.

The display's fee raster is synthesized from aggregate vsize and fee-range
data. A cell does not represent one transaction.

Compatible APIs can report `blockVSize` as a fractional `weight / 4` value.
Chain Watcher accepts only finite, positive values up to 1,000,000 virtual
bytes and rounds them upward for integral storage, so projected fullness is
never understated.

An empty projection array is a successful “no candidate” update: the previous
projection is cleared without inventing zero-valued metrics. A projected height
is shown only while the independently polled confirmed tip is fresh; after a
chain-source failure, the projection remains visible but its derived height is
omitted until the tip recovers.

## Origin evidence

Origin evidence is independent from candidate richness:

| Evidence | Truthful meaning | Default treatment |
|---|---|---|
| Unknown | No attribution evidence | Ordinary new-block transition |
| Mempool pool attribution | Third-party API tag matches the configured pool slug | “Attributed to …” and a subtle highlight |
| Pool announcement | Connected pool announced a solve | Provisional announcement pending chain confirmation |
| Coinbase fingerprint match | Confirmed coinbase matches configured evidence | “Likely pool block” / “Pool match” |
| Exact Stratum job match | Confirmed coinbase structurally matches recent observed work | Strong pool-job-confirmed treatment |
| Local submit accepted | Local mining software reported an accepted solve and chain data agrees | Strong local-pool treatment |

Only third-party mempool attribution can be produced by the live alpha path.
It is not authenticated proof. Synthetic fixtures may exercise stronger
wording, but production state cannot manufacture those evidence levels.

Reorgs remove or revise attribution associated with a displaced block.
Celebrations are deduplicated by block hash or event identifier.
