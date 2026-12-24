// Which of the saved networks (up to 3, the first one preferred) the stick hangs on.
// Only decisions, no Wi-Fi calls: tested on a computer (scripts/test_links.cpp).
//   lost            -> look for all of them, in order, and join the first one there
//   no internet 12 s -> another one that is there; the bad one rests
//                      3 min, then 6, 12 ... 48
//   on a lower one  -> every minute a look for the better ones, back when it is quiet
// The looks go to one known channel only (0.1 s): a look at all channels throws the
// stick's own devices out. All channels only now and then while nothing is joined.
// calm = the net comes another way meanwhile (Bluetooth): never all channels at once,
// but one per look, in turn with the known one. And one that could not be joined really
// rests (1, 2, 4, 8 min): every try in vain takes the radio through all channels.
#pragma once
#include <stdint.h>
struct Links {
  enum Do { NONE, SCAN, JOIN, LEAVE_JOIN, GIVE_UP };
  struct Act { Do d; int k; int ch; };  // ch 0 = all channels
  enum St { IDLE, LOOKING, JOINING, UP, PROBING };
  static const int MAXN = 3;
  int n = 0, cur = -1;
  uint8_t ch[MAXN] = {0, 0, 0};
  St st = IDLE;
  int64_t bad[MAXN] = {0, 0, 0};
  bool calm = false;

  void reset(int count, int keep, int64_t now) {  // the list changed; keep = where the joined one is now, -1 = none
    n = count;
    q = 0; fails = 0; round = 0; full = true;
    for (int i = 0; i < MAXN; i++) { bad[i] = 0; jf[i] = nf[i] = 0; }
    cur = keep;
    st = keep >= 0 ? UP : IDLE;
    at = now + 300;
    if (keep >= 0) { okAt = upAt = now; homeAt = now + 3000; pr = 0; }
  }
  Act step(int64_t now, bool net, int clients, bool quiet) {
    if (n <= 0) return {NONE, 0, 0};
    if (st == JOINING && now > at) { down(now); return {GIVE_UP, 0, 0}; }
    if (st == IDLE && now >= at) {
      while (q < n && resting(q, now) && (calm || (round < 1 && !all_rest(now)))) q++;  // nothing else there: the resting ones too
      if (q >= n) { end_round(now); return {NONE, 0, 0}; }
      const int every = clients > 0 ? 20 : 3;
      st = LOOKING;
      // one that was never seen (a 5 GHz network, say): with devices on us not all channels each
      // time either, that took the radio away half of the time (nonchan 2026-12-25: 1.0 Mbps)
      if (calm || (clients > 0 && !full && !ch[q] && round % every != every - 1)) return {SCAN, q, ch[q] && round % 2 == 0 ? (int)ch[q] : 1 + (turn++ / n) % 13};
      return {SCAN, q, full || !ch[q] || round % every == every - 1 ? 0 : ch[q]};
    }
    if (st == UP) {
      if (net) { okAt = now; nf[cur] = 0; }
      const bool dead = n > 1 && now - (okAt > upAt ? okAt : upAt) > 12000;
      if (!dead && cur > 0 && now >= homeAt && (quiet || now > homeAt + 600000)) why = 1;
      else if (dead && now >= escAt) why = 2;
      else return {NONE, 0, 0};
      const int end = why == 1 ? cur : n;
      while (pr < end && (pr == cur || resting(pr, now) || !ch[pr])) pr++;  // never seen yet: no channel to look at
      if (pr >= end) { pr = 0; if (why == 1) homeAt = now + 60000; else escAt = now + 10000; return {NONE, 0, 0}; }
      st = PROBING;
      return {SCAN, pr, ch[pr]};
    }
    return {NONE, 0, 0};
  }
  Act scanned(int64_t now, bool found, int c) {
    if (st == LOOKING) {
      if (found) { ch[q] = (uint8_t)c; cur = q; st = JOINING; at = now + 15000; return {JOIN, q, c}; }
      q++;
      st = IDLE;
      if (q >= n) end_round(now); else at = now;
    } else if (st == PROBING) {
      if (found) {
        ch[pr] = (uint8_t)c;
        if (why == 2) { bad[cur] = now + (180000LL << nf[cur]); if (nf[cur] < 4) nf[cur]++; }
        cur = pr; pr = 0;
        st = JOINING;
        at = now + 15000;
        return {LEAVE_JOIN, cur, c};
      }
      pr++;
      st = UP;
    }
    return {NONE, 0, 0};
  }
  void joined(int64_t now) {
    if (cur < 0) return;
    jf[cur] = 0;
    st = UP; upAt = okAt = now; homeAt = now + 60000; escAt = 0; fails = 0; pr = 0; q = 0; round = 0; full = false;
  }
  void down(int64_t now) {
    if (st == JOINING) { fails++; if (cur >= 0 && (n > 1 || calm)) { bad[cur] = now + (60000LL << (calm && jf[cur] > 3 ? 3 : jf[cur])); if (jf[cur] < 6) jf[cur]++; } at = now + (fails < 6 ? 1000 : 4000); }
    else { at = now + 300; round = 0; }
    st = IDLE; cur = -1; q = 0; pr = 0;
  }
  Act go(int64_t now, int k) {  // by hand: this one now, and 10 min no way back by itself
    if (k < 0 || k >= n || st == LOOKING || st == PROBING) return {NONE, 0, 0};
    const bool was = st == UP;
    bad[k] = 0; cur = k; st = JOINING; at = now + 15000; hand = now + 600000;
    return {was ? LEAVE_JOIN : JOIN, k, ch[k]};
  }
  void after_join(int64_t now) { if (hand > now) homeAt = hand; }  // call after joined()

 private:
  int q = 0, pr = 0, round = 0, fails = 0, why = 0;
  int turn = 0;
  bool full = true;
  uint8_t jf[MAXN] = {0, 0, 0}, nf[MAXN] = {0, 0, 0};  // times in a row: not joined, no internet
  int64_t at = 0, upAt = 0, okAt = 0, homeAt = 0, escAt = 0, hand = 0;
  bool resting(int k, int64_t now) const { return bad[k] > now; }
  bool all_rest(int64_t now) const { for (int i = 0; i < n; i++) if (bad[i] <= now) return false; return true; }
  void end_round(int64_t now) { q = 0; round++; full = false; at = now + (round < 10 ? 1500 : 4000); }
};
