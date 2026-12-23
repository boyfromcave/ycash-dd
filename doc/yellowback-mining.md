# Ycash Yellowback (YED) — pool operator runbook

This is what a mining pool runs, watches and does for Ycash Yellowback (YED) on the **vault
upgrade line** (`UPGRADE_VAULT`, docs/plans/yellowback-upgrade-plan.md §5, §15.10). The user guide
is `doc/yellowback.md`; the protocol is `doc/yellowback-spec.md`; the RPC surface is
`doc/yellowback-rpc.md`.

Since the vault upgrade Yellowback's rules are **consensus**: every upgraded node rejects a block
that spends a YED vault against them, from the upgrade height, whoever mined it (U-21). A pool
therefore has nothing to enforce, signal or switch off: pool signalling, lock-in, the work valve,
the kill switch, catch-up suppression, filter-only mode and the sunset of the v2/v3 runbook are
retired (plan §6). What remains for a pool is optional and paid: the **quote tag**.

## 1. What a pool does, in one paragraph

Run the release `ycashd` (an upgraded node, as for any Ycash network upgrade) with a payout
address, run the **quote agent** beside it (a small Python process that fetches YEC/USD from
exchanges and pushes one number into the node with `yed_setquote`), and mine as before. While the
node holds a fresh quote it puts a 36-byte **tag** into every coinbase it builds — the quote and
the hash of the payout key — and pools that quote are paid fees by the users who mint, redeem and
claim. A pool that does not quote mines untagged blocks and is still a full participant in
consensus. Watch three RPC fields; act only on the situations in §9.

## 2. Options

`ycash.conf` of the pool's node:

```
yellowbackpayoutaddress=s1…        # where fees arrive; must be a P2PKH (s1…) address of this wallet
```

YED needs no enabling flag: it is on wherever `UPGRADE_VAULT` and the network's YED attestor set
are configured (U-22; regtest: `-nuparams=6d5b7a31:<h> -yellowbackattestorset=<setid>`).

| Option | Default | Meaning |
|---|---|---|
| `-yellowbackpayoutaddress=<s1…>` | `-mineraddress` when that is a transparent P2PKH address | the key the tag names for fees (MINER-2); without one the node emits **no tag** |
| `-yellowbackquotemaxage=<sec>` | `1800` | a stored quote older than this is not put in the tag (the template is then untagged) |
| `-yellowbackpreferredpayee=<s1…>` | unset | the wallet side only: where this node's own mints/redemptions pay their fee when that key is eligible |
| `-reindex-yellowback` | off | wipe and rebuild the index from the blocks on disk |
| `-debug=yellowback` | off | log category |

Retired with the upgrade and **ignored** (logged at start): `-yellowbacksignal`,
`-yellowbackenforce`, `-yellowbacktemplatepolicy`, `-yellowbackrequirehealthy`.
`-yellowbackstartheight` and `-yellowbackenforceuntil` are init errors (finding (31)).

`-prune` keeps every block from 288 below the vault activation height (the index replays from that
height; `doc/vault-rpc.md`, the vault prune floor). `-datacarrier`
stays at its default (`-datacarrier=0` drops every `OP_RETURN` transaction from the mempool of a
relaying node; the index does not care either way).

## 3. The coinbase tag and your stack

The node keeps the current tag in the coinbase flags every template carries, so:

| Your stack | What to do |
|---|---|
| internal miner / solo `generate` | nothing |
| `getblocktemplate` and you use `coinbasetxn` as your coinbase | nothing: the tag is already in `coinbasetxn.data` |
| `getblocktemplate` and you assemble your own coinbase | append the bytes of `coinbaseaux.flags` **verbatim** (they begin with the `0x24` push opcode) after the BIP34 height push and before your extranonce and text; keep your own text ≤ ~55 bytes so the scriptSig stays ≤ 100 bytes |
| a stratum layer that honours neither | use the per-stack note in `contrib/yellowback/pool/README.md`, or switch to the `coinbasetxn` path |

Refresh the template every block: the tag's price changes as the agent publishes. (The node
caches a template for up to 5 s and rebuilds it on a new tip or a mempool change, not on a new
quote, so the first template after a quote update can still carry the previous price — at most
one block's worth.)

**A verified stack:** `yolo` (`boyfromcave/yolo`, Rust, the rewrite of the Perl
`stratumsolo`/`stratumpool`/`cenote`, one program with `--payout` and `--text` flags) carries
the tag in every flag combination and is exercised on regtest by
`qa/rpc-tests/yellowback_stratum.py` and the devnet's `--stratum` pool seat. The Perl `cenote`
does **not** carry it; see `contrib/yellowback/pool/README.md`, per-stack notes.

**Verify** on a block you mined: `contrib/yellowback/pool/check-coinbase <height>` (add `--
-datadir=…` or any `ycash-cli` option) prints `kind: quote`, the price, the source mask and the
payout key; `ycash-cli yed_gettag <height>` is the node's own reading and must agree.

## 4. The quote agent

`contrib/yellowback/yellowback-quote` (Python ≥ 3.11, standard library only; nothing inbound: no
listening socket, no TLS server).

```
cp contrib/yellowback/pool/yellowback-quote.toml.sample /etc/yellowback-quote.toml   # edit [node] and [[sources]]
chmod 600 /etc/yellowback-quote.toml                                                 # it may hold the node's RPC password
yellowback-quote sources --conf /etc/yellowback-quote.toml                           # what every source resolves to right now
yellowback-quote --conf /etc/yellowback-quote.toml                                   # the daemon (systemd / launchd units in contrib/yellowback/pool/)
```

The sample authenticates with the node's cookie file (`rpc_cookie`, re-read on every call), which
keeps the secret out of this file. With `rpc_user`/`rpc_password` instead, the file must be mode
0600 — the agent refuses a group- or world-readable one (`--insecure-config-permissions`
overrides) — and the agent refuses to send those credentials as cleartext Basic auth over plain
`http://` to any host but loopback (run it beside the node, tunnel to `127.0.0.1`, or use
`https://`; `allow_insecure_rpc = true` insists). `--mock-price` is for regtest: on any other
network the agent exits 2 unless `--i-know-this-is-not-regtest` is given.

Every `poll_seconds` (75, one block; 60-75 s suits the 75 s block) it fetches the configured
sources, takes each source's 15-minute volume-weighted (or time-weighted) average, drops outliers,
requires `min_sources` live sources from `min_venues` venues (a source that misses one fetch stays
live: `silence_seconds` 180), and calls `yed_setquote <priceMicroUsd> <sourceMask>` on your node on
every poll, so your tag's price is never older than one poll. Each call rebuilds the node's cached
template; a pool such as yolo sends its miners a new job only when the tag's bytes change (a new
price), not for the same price again.
**After two consecutive failed aggregates it calls `yed_setquote 0`** so your templates carry no
tag at once (L5) rather than a stale price; it resumes on the next good aggregate. The node's
own `-yellowbackquotemaxage` clock (30 minutes) is the backstop for a dead agent. An RPC failure
(node down, wrong password, index unhealthy) is logged and retried on the next poll; the daemon
never exits for it. A node where Yellowback is not active yet answers every `yed_*` call with
"Method not found": the agent says so once and keeps asking every poll, so it can be started
before a network's attestor set exists and begins quoting when the node does. Exit codes: `0`, `1` nothing published (`--once`, for cron), `2` bad
configuration.

The `sourceMask` bits are informational (bit 0 SafeTrade, 1 CoinGecko, 2 CoinMarketCap, 3 Nonkyc;
4–15 unassigned). A pool whose quotes stray from its peers' loses the default fee income: wallets
pick a payee among the pools that quoted recently, weighted against those whose quotes were far
from the medians.

**Your quote agent must actually track the market (PIN-1, v3).** Once attestors are armed, the
node compares the attested prices confirmed in bundles over the last `PIN_WINDOW` blocks; when
they moved by more than `PIN_DELTA_BPS` (5 %) between the lowest and the highest bundle in that
window, every pool key whose tags in the window all carry **one constant price** (at least
`PIN_MIN_TAGS` of them) is treated as pinned and drops out of the cross-section medians for that
height. A hard-coded or long-stale quote therefore stops counting exactly when the market moves —
the moment it matters — and a pinned pool's tags contribute no price until its quotes move again.
This is a property of the quote, not of the agent: `yellowback-quote` publishes the live aggregate
and stops tagging on failure precisely so its quotes never look constant.

## 5. Monitoring

Three things, in order of urgency:

```
ycash-cli yed_getinfo | jq '{healthy, upgrade, miner}'
ycash-cli yed_listminers                       # own accuracy and penalty among the recent quoters
contrib/yellowback/pool/monitor-quote.sh       # exit 0 iff the next tag is a fresh quote and the key is eligible (cron / Nagios / textfile)
```

| Field | Normal | Act when |
|---|---|---|
| `miner.quoteKind` / `quoteAgeSeconds` | `"quote"`, age well under `-yellowbackquotemaxage` | `"none"` for more than a few polls: the agent is down or fails closed (its log says `no aggregate` or `yed_setquote … failed`) |
| `miner.registered` / `miner.eligible` | `true` / `true` once you have quoted in the last 100 blocks | `false` after you have been quoting for a while: your quotes are being dropped or your key is not the one in the tag |
| `healthy` | `true` | never seen `false` for long: a node whose index is unhealthy **stops** (`AbortNode`, finding (32)), because it cannot validate blocks without it; restart with `-reindex-yellowback` |

## 6. Reindexing

A node that must rebuild its chainstate runs a plain `ycashd -reindex`; the Yellowback index is
rebuilt with it, block by block, as part of validation. `-reindex-yellowback` alone rebuilds only
the Yellowback index. There is no enforcement to switch off first and nothing is suppressed in
initial block download: the module's verdict is consensus like every other rule.

## 7.–8. (retired)

The v2/v3 sections *Catch-up suppression* and *The sunset* described node-local enforcement
conjuncts that the vault upgrade removed (plan §6, U-21). A Yellowback rule change is a network
upgrade with a new branch ID, like any other Ycash consensus change (plan §8).

## 9. Incident playbook (skeleton, P14)

The contact list and the on-call owner are filled in before mainnet activation; until then the
pool channel of the Ycash Discord is the contact. **Cadence for every incident that needs code: a
fix release within 7 days; a post-mortem in `doc/yellowback-incidents.md` within 14 days, with the
regtest case that reproduces it added to the suite before the fix release is tagged.**

| | On-call owner | Contact |
|---|---|---|
| Yellowback module | *to be named before mainnet activation* | — |
| Pool A / B / C | *filled in from the launch-bar survey* | — |

**Scenario 1 — the upgraded network disagrees about a block** (a consensus bug in the module or
the primitive). What you see: nodes on one release reject a block that others accept, a fork in
`getchaintips`. What to do: as for any Ycash consensus incident — stay on the release the
coordinator names, post `ycash-cli yed_getblockverdict <hash>` and `yed_getinfo` to the on-call
owner. There is no per-pool switch: the fix is a release.

**Scenario 2 — a wrong-price claim.** What you see: a claimant intent on a vault that is not
underwater at the market. What happens: the YED attestor set cancels it during `CLAIM_DELAY`
(I-2, `vault_buildcancel` + `set_signcancel`); the claimant's burn is refunded (CAN-1; the U-24 forfeit was given up). Nothing to
do on the pool.

**Scenario 3 — price manipulation** (a pool, or a majority of quote-tagged blocks, moves a median).
What you see: `yed_listminers` shows one payout key with a large share of quote-tagged blocks and a
poor accuracy figure; `yed_getprice` moves against every exchange. What to do: pools compare
`yed_listminers`; the on-call owner asks pools to set `-yellowbackpreferredpayee` away from the
offender. Mints size at the lower of the pool and attestor prices and claims open at the higher,
and the attestor set can cancel a wrong-price claim, so the arithmetic and the cancel bound the
damage; there is no signal to withdraw any more.

## 10. (retired) Filter-only mode

Since the upgrade every node that follows the chain validates the module; a node that does not
run an upgraded release cannot follow the chain past the upgrade height at all (finding (37)).
There is no filter-only mode to choose.

## 11. The payout key and backups

The payout address is a hot-wallet key of the node the pool runs. Fees arrive there as
ordinary transparent YEC outputs; nothing about the module is stored in the wallet. **Back up that
node's `wallet.dat` like any other hot wallet**, and back it up again after `importprivkey` or a
new keypool. Losing the key loses the fees paid to it; it changes nothing for the users who paid
them (an unspendable payout key only sends the payer's fee to nobody). A pool may quote from many
keys; the launch bar counts operators, not keys.

## 12. Quick reference

```
# start
yellowbackpayoutaddress=s1… ; yellowback-quote --conf …
# watch
yed_getinfo (healthy, upgrade, miner.*) ; yed_listminers ; monitor-quote.sh
# verify a block
contrib/yellowback/pool/check-coinbase <height> ; ycash-cli yed_gettag <height>
# rebuild
ycashd -reindex            (-reindex-yellowback for the index alone)
```

## 13. Paying each miner at its own address (`getcoinbasetemplatefor`)

A pool that pays every miner in the coinbase of the block it finds keeps `getblocktemplate` as it
is and asks the node for one coinbase per miner:

```
getcoinbasetemplatefor "address" {"previousblockhash": "<hex>", "txids": ["<hex>", ...]}
```

- `address` is the miner's payout address: transparent (P2PKH or P2SH), Sapling, or post-quantum
  plain YEC (`sqf…` / `sqs…`). A Sapling address needs Heartwood at the next height, a post-quantum
  one the Vault upgrade.
- The second argument names the template the pool holds: `previousblockhash` of the
  `getblocktemplate` reply and the `hash` of every entry of its `transactions`, in order. It has
  exactly these two keys. **There is no amount argument**: the node derives the amount itself.
- The answer is a complete coinbase (`data`, `hash`) and the numbers it was built from: `height`,
  `subsidy`, `fees` (the sum of the named transactions' fees, from the node's mempool), `fund` and
  `fundrule`, `amount`, `txcount`, `flags`, `sigops`, `addresstype`.
- `amount = subsidy - fund + fees`, always. `fund` is the development-fund output of this node's
  own coinbase at that height: `subsidy / 20` while the mandate lasts (`fundrule` `"mandated"`),
  afterwards the node's `-ydf` share of the subsidy (`"optional"`; `-ydf` defaults to 0, and then
  there is no such output and `fundrule` is `"none"`). So a miner paid through this call and a
  miner whose script the pool writes into the stock coinbase are paid the same.
- The pool builds its job from the stock template's header fields, this coinbase and exactly the
  named transactions, in the template's order. It may append to the scriptSig after the height push
  (keeping `flags` verbatim) and must change nothing else. Dropping a transaction makes the block
  invalid (`bad-cb-amount`); adding one leaves its fee unclaimed.
- The node keeps nothing between calls, and `getblocktemplate` and `submitblock` are unchanged.
  The call needs neither a wallet nor `-mineraddress`.
- A reward paid to a transparent address (ECC or post-quantum) is spendable after 101 confirmations and, on
  mainnet and the testnets, can then only be sent to shielded addresses with no change: a miner
  uses `z_shieldcoinbase` from its address (ECC or, since beta4, post-quantum) to a Sapling address;
  a post-quantum miner may also `z_sendmany` the exact amount (`doc/yellowback-rpc.md`, "A post-quantum miner shields its coinbase"; for a pool and its
  miners, "A reward paid to a post-quantum address" below). A reward paid to a Sapling address needs
  neither.
- The call checks that each named transaction is in the mempool, not that the set is complete or in
  order: a child named without its parent is answered (with the child's fee), and the block of that
  set is invalid for the missing input. Name `getblocktemplate`'s list verbatim.
- The `sigops <n>` of `coinbase-does-not-fit` is what the block-validity rule counts (legacy plus
  P2SH signature operations, as `ConnectBlock`), not the mempool policy's 20 per `OP_CHECKPQSIG`
  that `getblocktemplate`'s per-transaction `sigops` includes.

Errors a pool handles:

| Code | Message | What to do |
|---|---|---|
| -1 | `template-stale: previousblockhash is not the tip` | fetch `getblocktemplate` again |
| -1 | `template-stale: transaction is not in the mempool: <txid>` | fetch `getblocktemplate` again |
| -1 | `coinbase-does-not-fit: block size <n> exceeds <limit>` (or `sigops <n> exceed <limit>`) | the named transactions leave no room for this coinbase (a Sapling coinbase is about 1,000 bytes larger than a transparent one); keep the miner on its previous job until the next template |
| -5 | `Invalid address`, `Address type cannot receive a coinbase: <type>`, `Address type cannot receive a coinbase at height <height>: <type>` | refuse the miner |
| -8 | `template must be an object with exactly the keys previousblockhash and txids`, and the other shape errors | a defect in the caller |
| -1 | `unsupported: the header commits to the coinbase at height <height>` | NU5 rules; no Ycash network activates them |
| -32603 | `coinbase construction failed: <detail>` | never expected |

It also refuses as `getblocktemplate` does (`Ycash is not connected!`, `Ycash is downloading
blocks...`, `yellowback-unhealthy: …`).

A Sapling answer costs one Sapling output proof (made outside the node's main lock); the other
kinds cost a mempool lookup per transaction. Each call occupies one RPC thread while it runs: cap
the requests a pool has in flight and set `-rpcthreads` to that cap plus two or more, so that
`submitblock` never waits behind proofs. The quote tag in the answer is the node's current one
(`flags`), which is the one to mine.

### A reward paid to a post-quantum address

The steps below hold **before the post-quantum coinbase height (step 1)** of the PQREADY coinbase rule
([`pqready.md`](pqready.md), "The coinbase rule"), which is every network with no step 1 height, so
every public network today. From step 1 the mature reward of a post-quantum address is spent with
`z_sendmany` like any other coin (transparent recipients, change), and from the post-quantum-only
coinbase height (step 2) the same holds for a legacy transparent reward; `z_shieldcoinbase` stays
valid at every height.

- **Pay it to an address held in a ycashd or yewd wallet; a YEW app or web address is not suitable.**
  A legacy coinbase output must be shielded first until step 2, and a post-quantum one until step 1, to a Sapling
  address, at the exact amount (the selected rewards less the fee, no change). The YEW phone app and the web wallet cannot do that: they cannot
  tell that a coin is a coinbase (the light-client coin listing, lightwalletd's `GetAddressUtxos`,
  carries no such flag), so they show the reward as spendable, and the node refuses their sends until
  the coin is 100 blocks deep and the send has only shielded recipients and no change.
- **Already paid at a YEW app or web address?** The reward is not lost. Restore the YEW recovery
  phrase in yewd (`-mnemonicfile=<file>`, a new wallet, which then scans from genesis), `z_sendmany`
  the exact amount from the post-quantum address to a Sapling address of that wallet, as below, and
  then send it on from the Sapling address. The full procedure is in the yewd README
  ([`yew/yewd/README.md`](https://github.com/boyfromcave/yew/blob/upgrade/vault/yewd/README.md#recovering-a-mining-reward-paid-to-a-yew-address)).
- **Move it with `z_sendmany` from the address to a shielded address**, once it has 101
  confirmations (`listunspent` and `balance_pq` show it from then on). The wallet takes the
  address's largest coins first, and a selection that holds a coinbase allows no change, so name an
  amount, read the exact amount in the refusal, and send that. An amount within the largest reward
  selects that one coin, so a call moves one reward unless the amount named is more than it: then
  the next coin joins, and the refusal names the amount for every coin selected. With two rewards of
  6.25 at an FN-DSA address (amounts made up; the fees are this node line's regtest figures for one
  and two FN-DSA inputs, an SLH-DSA input costs more, 0.000275 for one, and the refusal always names
  the exact figure):

  ```
  z_sendmany "<sqf… address>" '[{"address":"<ys1… address>","amount":1}]'
    -> -4 When shielding coinbase funds, the wallet does not allow any change. The proposed transaction
          would result in 5.24994 in change. To spend the selected coins, send exactly 6.24994 to shielded
          recipients (the 6.25 selected less the fee 0.00006).
  z_sendmany "<sqf… address>" '[{"address":"<ys1… address>","amount":7}]'
    -> -4 … would result in 5.499885 in change. To spend the selected coins, send exactly 12.499885 to
          shielded recipients (the 12.50 selected less the fee 0.000115).
  z_sendmany "<sqf… address>" '[{"address":"<ys1… address>","amount":12.499885}]'
    -> both rewards in one transaction: no transparent output, Sapling outputs only
  ```

  Sending 6.24994 instead moves the one reward and leaves the other for the next call.
- **ycashd and yewd move it with `z_shieldcoinbase` (beta4)**: named as the `fromaddress`, a
  post-quantum address shields its mature rewards to one Sapling address at the exact amount (the
  rewards less the fee), with no change, largest first, up to `limit` (default 50; 0 or more than
  100 means 100, `MAX_PQ_INPUTS_PER_TX`); `remainingUTXOs` counts the rest for the next call. The
  fee is the one the exact-amount `z_sendmany` below names for the same rewards (an explicit fee
  below it is refused). The same call, arguments and refusals on both C++ lines and in yewd:

  ```
  z_shieldcoinbase "<sqf… address>" "<ys1… address>"
    -> {"remainingUTXOs": 0, "remainingValue": 0.00, "shieldingUTXOs": 2, "shieldingValue": 12.50, "opid": …}
  z_shieldcoinbase "<sqf… address>" "<ys1… address>"      (only immature rewards)
    -> -6 Could not find any coinbase funds to shield. The address holds 6.25 YEC of immature mining
          rewards (coinbase); a mining reward can be shielded after 101 confirmations, the first of
          these in 37 more blocks.
  ```

  `z_shieldcoinbase "*"` still takes ECC rewards only, and `z_mergetoaddress` leaves coinbase out.
  Before step 1 a transparent (ECC or
  post-quantum) recipient never receives it; the refusal names the mining rewards the address holds
  and the exact amount that sends them to one Sapling address, for example (beta4):

  ```
  z_sendmany "<sqf… address>" '[{"address":"<ys1… address>","amount":1}]'
    -> -6 Insufficient transparent funds: this address has no coins this send can spend. The address
          holds 12.50 YEC of mining rewards (coinbase), which can only be sent to a shielded (Sapling)
          address, with no change: send exactly <a> to one Sapling address (the 12.50 of rewards less
          the fee <f>).
  ```

  A reward under 101 confirmations is named with the confirmations it still needs, coins that
  `minconf` left out are named with it, `sendtoaddress` and `sendmany` say when the wallet's only
  funds are such rewards and that `z_sendmany` moves them, and `z_shieldcoinbase "*"` that naming
  the address shields them.
- **A transparent (ECC) reward and a Sapling reward are unchanged**: an ECC reward is shielded with
  `z_shieldcoinbase` after 101 confirmations, a Sapling reward is an ordinary note.
