# SPDX-License-Identifier: GPL-2.0-or-later
"""One local profile per account. No pre-enrolled seed or imported samples."""
from dataclasses import dataclass, replace
import hashlib
import math
import os
from pathlib import Path
import stat
import tempfile
import time

FRAME = 78 * 62
MIN_SCORE = 12
BREAKS = (4, 8, 11, 14, 17, 20, 22, 24, 26, 28, 30)
OPS = ('learn', 'judge', 'arm', 'disarm', 'forget', 'extend')
MAGIC = b'DFP1'


class Refused(Exception):
    pass


def require(value, reason='unavailable'):
    if not value:
        raise Refused(reason)


def parse(line):
    if line == b'list\n':
        return 'list', None
    for op in OPS:
        for slot in range(10):
            if line == f'{op} {slot}\n'.encode('ascii'):
                return op, slot
    raise Refused('denied')


def quality(pixels):
    # The same 42 interior tiles and thresholds as the Daisy live gate.
    require(type(pixels) is bytes and len(pixels) == FRAME, 'sensor')
    active, coherence = 0, []
    for y in range(1, 61, 10):
        for x in range(4, 74, 10):
            total = square = xx = yy = xy = 0
            for v in range(y, y + 10):
                for i in range(v * 78 + x, v * 78 + x + 10):
                    n = pixels[i]
                    total += n
                    square += n * n
                    dx = pixels[i+1] - pixels[i-1]
                    dy = pixels[i+78] - pixels[i-78]
                    xx += dx*dx
                    yy += dy*dy
                    xy += dx*dy
            active += square*100 - total*total > 6250000
            coherence.append(math.hypot(xx-yy, 2*xy) / max(1, xx+yy))
    coherence.sort()
    require(active >= 36, 'partial')
    require(round(50 * (coherence[20] + coherence[21])) >= 76, 'blur')


@dataclass(frozen=True, repr=False)
class Profile:
    slot: int = -1
    goal: int = 20
    frames: tuple = ()
    armed: bool = False

    def validate(self):
        require(self.goal in (20, 30) and 0 <= self.slot < 10)
        require(1 <= len(self.frames) <= self.goal)
        require(self.goal == 20 or len(self.frames) >= 20)
        require(not self.armed or len(self.frames) == self.goal)
        require(all(len(f) == FRAME for f in self.frames))
        require(len(set(self.frames)) == len(self.frames))

    def status(self, again=False, matched=None):
        return dict(event='profile', slot=None if self.slot == -1 else self.slot,
                    n=len(self.frames), goal=self.goal, armed=self.armed,
                    again=again, matched=matched)


class Store:
    def __init__(self, base, account, owner=0):
        self.base = Path(base)
        self.owner = owner
        self.path = self.base / (hashlib.sha256(account).hexdigest() + '.dfp')
        st = self.base.lstat()
        require(stat.S_ISDIR(st.st_mode) and st.st_uid == owner and not st.st_mode & 0o077)

    def read(self):
        try:
            fd = os.open(self.path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        except FileNotFoundError:
            return Profile()
        with os.fdopen(fd, 'rb') as src:
            st = os.fstat(fd)
            require(stat.S_ISREG(st.st_mode) and st.st_uid == self.owner
                    and st.st_nlink == 1 and not st.st_mode & 0o077)
            raw = src.read(41 + 30*FRAME)
        require(40 < len(raw) <= 40 + 30*FRAME and raw[:4] == MAGIC)
        payload, digest = raw[:-32], raw[-32:]
        require(hashlib.sha256(payload).digest() == digest)
        slot, goal, count, armed = payload[4:8]
        require(armed in (0, 1) and len(payload) == 8 + count*FRAME)
        profile = Profile(slot, goal, tuple(payload[i:i+FRAME]
                          for i in range(8, len(payload), FRAME)), bool(armed))
        profile.validate()
        return profile

    def save(self, profile):
        if not profile.frames:
            self.path.unlink()
        else:
            profile.validate()
            header = bytes((profile.slot, profile.goal, len(profile.frames), profile.armed))
            payload = MAGIC + header + b''.join(profile.frames)
            fd, temp = tempfile.mkstemp(dir=self.base, prefix='.pending-')
            try:
                with os.fdopen(fd, 'wb') as out:
                    out.write(payload)
                    out.write(hashlib.sha256(payload).digest())
                    out.flush()
                    os.fsync(out.fileno())
                os.replace(temp, self.path)
            finally:
                Path(temp).unlink(missing_ok=True)
        fd = os.open(self.base, os.O_DIRECTORY | os.O_RDONLY | os.O_NOFOLLOW)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def votes_for(profile, sample, match):
    quality(sample)
    require(sample not in profile.frames, 'duplicate')
    votes = match(profile.frames, sample)
    require(len(votes) == len(profile.frames) and
            all(type(v) is int and 0 <= v <= 240 for v in votes), 'scoring')
    return [i for i, score in enumerate(votes) if score >= MIN_SCORE]


def compare(profile, sample, match):
    return len(votes_for(profile, sample, match))


def select_centre(neighbours):
    """Choose one group, resolving a dense tie only through a shared view.

    Try every mutual pair without committing to any of them. A third
    member must match both, then every addition must match at least two
    existing members. A single link between groups cannot merge them.
    """
    groups = {}
    for i, links in enumerate(neighbours):
        for j in sorted(links):
            if j <= i or not links.intersection(neighbours[j]):
                continue
            members = {i, j}
            order = [i, j]
            while True:
                options = [(len(edges & members), len(edges), k)
                           for k, edges in enumerate(neighbours) if k not in members]
                support, _, k = max(options, default=(0, 0, 0))
                if support < 2:
                    break
                members.add(k)
                order.append(k)
            # Different starting pairs can yield the same set. Prefer a
            # well-connected pair for later additions to this profile.
            rank = (len(links & neighbours[j]),
                    len(links & members) + len(neighbours[j] & members))
            key = frozenset(members)
            if key not in groups or rank > groups[key][0]:
                groups[key] = rank, tuple(order[:8])
    largest = max(map(len, groups), default=0)
    winners = [group for group in groups if len(group) == largest]
    if len(winners) == 1:
        return groups[winners[0]][1]
    # Two distinct poses can have one intermediate view in common. A
    # single edge between different views is insufficient. Require three
    # mutually corroborating views on EACH side in addition to the pivot.
    # Check the whole groups before truncating to the eight-view budget.
    if len(winners) != 2 or largest < 4:
        return ()
    first, second = winners
    shared = first & second
    if len(shared) != 1 or any(not (group - {i}) <= neighbours[i]
                               for group in winners for i in group):
        return ()
    pivot, = shared
    left, right = sorted(first - shared), sorted(second - shared)
    return (pivot, *left[:3], *right[:3], *sorted(left[3:] + right[3:])[:1])


class Enrollment:
    """A short approval lease is confined to one process, session, slot and draft."""
    def __init__(self, capture, match, now=lambda: time.clock_gettime(time.CLOCK_BOOTTIME)):
        self.capture, self.match, self.now = capture, match, now
        self.lease = None

    def batch(self, slot, candidates, live):
        # Ordering by contents keeps tie-breaking independent of capture
        # order. Never compare a frame with itself or count a one-way hit.
        views = tuple(sorted(candidates))
        votes = []
        for i, sample in enumerate(views):
            live()
            refs = Profile(slot, frames=views[:i] + views[i+1:])
            hits = votes_for(refs, sample, self.match)
            live()
            votes.append({j if j < i else j+1 for j in hits})
        neighbours = [{j for j in row if i in votes[j]} for i, row in enumerate(votes)]
        chosen = select_centre(neighbours)
        live()
        return tuple(views[i] for i in chosen)

    def seed(self, slot, emit, guard):
        # Only this request owns the unsaved views. No first-pair bias.
        candidates = []
        deadline = min(self.now() + 65, self.lease[1])

        def live():
            guard()
            require(self.now() < deadline, 'timeout')

        for attempt in range(10):
            if attempt:
                # The reader has confirmed release. Leave a short pause
                # before its next empty-sensor calibration.
                for _ in range(5):
                    live()
                    time.sleep(.12)
            live()
            try:
                sample = self.capture(emit, live, False)
                live()
                quality(sample)
            except Refused as exc:
                if str(exc) not in ('partial', 'blur') or attempt == 9:
                    raise
                live()
                continue
            require(sample not in candidates, 'duplicate')
            candidates.append(sample)
            if len(candidates) >= 8:
                chosen = self.batch(slot, candidates, live)
                if chosen:
                    return Profile(slot, frames=chosen)
        raise Refused('unlinked')

    def add_view(self, profile, sample, guard):
        # Two votes are sufficient. In enrollment only, allow a reciprocal
        # link to the selected pair or to a later view supported by two earlier
        # samples. A single-link view cannot anchor another single link.
        hits = votes_for(profile, sample, self.match)
        if len(hits) == 1:
            i = hits[0]
            frames = profile.frames
            guard()
            if i >= 2:
                older = Profile(profile.slot, frames=frames[:i])
                require(compare(older, frames[i], self.match) >= 2, 'unlinked')
                guard()
            reverse = Profile(profile.slot, frames=(sample,))
            require(compare(reverse, frames[i], self.match) == 1, 'unlinked')
        else:
            require(len(hits) >= 2, 'unlinked')
        return replace(profile, frames=profile.frames + (sample,))

    def centre(self, profile, emit, guard):
        """Bounded retries within one authorised centre request only."""
        limit = 4 if len(profile.frames) < 4 else 8
        deadline = min(self.now() + 42, self.lease[1])

        def live():
            guard()
            require(self.now() < deadline, 'timeout')

        pending = []
        for attempt in range(3):
            if attempt:
                # Previous capture completed, including confirmed release.
                for _ in range(5):
                    live()
                    time.sleep(.12)
            live()
            sample = self.capture(emit, live, False)
            live()
            require(sample not in pending, 'duplicate')
            try:
                anchor = self.add_view(profile, sample, live)
            except Refused as exc:
                if str(exc) != 'unlinked' or attempt == 2:
                    raise
                pending.append(sample)
                continue
            live()
            # Earlier candidates cannot vote for one another. Each must
            # independently match at least two views in this fixed set,
            # including at least one from the original profile.
            result = anchor
            for candidate in pending:
                if len(result.frames) >= limit:
                    break
                if compare(anchor, candidate, self.match) >= 2:
                    result = replace(result, frames=result.frames + (candidate,))
                live()
            return result
        raise Refused('unlinked')

    def request(self, line, store, identity, guard, authenticate, emit):
        op, slot = parse(line)
        guard()
        p = store.read()
        if op == 'list':
            return p.status()
        initial = op == 'learn' and not p.frames
        require(p.slot == slot or (op == 'learn' and not p.frames), 'stale')
        complete = len(p.frames) == p.goal
        if op == 'learn':
            require(not complete and not p.armed, 'stale')
        if op == 'extend':
            require(complete and p.goal == 20 and not p.armed, 'stale')
        if op in ('arm', 'judge'):
            require(complete and (op != 'arm' or not p.armed), 'stale')
        if op == 'disarm':
            require(p.armed, 'stale')

        lease = (identity, slot, p.goal)
        if op != 'learn' or not self.lease or self.lease[0] != lease or self.now() >= self.lease[1]:
            self.lease = None
            authenticate()
            guard()
            if op == 'learn':
                self.lease = (lease, self.now() + 300)
        if op == 'forget':
            p = Profile()
        elif op == 'extend':
            p = replace(p, goal=30)
        elif op == 'disarm':
            p = replace(p, armed=False)
        elif initial:
            p = self.seed(slot, emit, guard)
        elif op == 'learn' and len(p.frames) < 8:
            p = self.centre(p, emit, guard)
        else:
            sample = self.capture(emit, guard, False)
            guard()
            if op == 'learn':
                p = self.add_view(p, sample, guard)
            else:
                matched = compare(p, sample, self.match) >= 2
                guard()
                if op == 'judge':
                    return p.status(matched=matched)
                require(op == 'arm' and matched, 'notclear')
                p = replace(p, armed=True)
        guard()
        if op == 'learn':
            require(self.lease is not None and self.now() < self.lease[1], 'timeout')
        store.save(p)
        if len(p.frames) == p.goal:
            self.lease = None
        return p.status(again=op == 'learn' and not initial and len(p.frames) not in BREAKS)
