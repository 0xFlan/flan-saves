#!/usr/bin/env python3
"""Golden tests for money: Flan Saves' C engine (money_tool, gta6_inventory.c) vs Save Garage's money.scan / money.patch.

  python3 golden_money.py MONEY_TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...] [-v] [--only=VARIANT,VARIANT]

Build the tool first (see money_tool.c). For every save, and for test variants of it
built with Save Garage's own row helpers (foreign Family Savings boxes under checking, extra rows under own boxes,
existing and over-cap 85,000 stacks, an empty bank, missing savings boxes, no 85,000 box, an empty pending account,
completed pending-ledger entries, cash for Lucia, an 'other' money row, crowded inventories), the C scan must equal
money.scan's items and mirrors, and every patch case must give byte-identical JSAV or both must refuse with the same
code. Port of Save Garage money.py (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). Saves are personal data: keep
them out of the repository.
"""
import json
import os
import subprocess
import sys
import tempfile

args = [a for a in sys.argv[1:] if a != '-v' and not a.startswith('--only=')]
verbose = '-v' in sys.argv
only = next((a[7:].split(',') for a in sys.argv[1:] if a.startswith('--only=')), None)    # --only=base,tier_gold: just these variants
tool, engine, saves = args[0], args[1], args[2:]
sys.path.insert(0, engine)
import money as M  # noqa: E402

work = tempfile.mkdtemp(prefix='g6money-')
SRC = os.path.join(work, 'in.jsav')


# ---------------------------------------------------------------- the two engines

def sg_patch(b, changes):
    try:
        out, _ = M.patch(b, changes)
        return out, None
    except M.SaveError as e:
        return None, str(e)
    except (KeyError, ValueError, TypeError, IndexError, AttributeError, OverflowError) as e:
        return None, 'bad_request'      # savedit._apply_core: a check's KeyError/ValueError/... is a bad_request


_loaded = [None]


def c_patch(b, changes):
    if _loaded[0] is not b:
        open(SRC, 'wb').write(b)
        _loaded[0] = b
    ed, dst = os.path.join(work, 'c.json'), os.path.join(work, 'out.jsav')
    json.dump(changes, open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'patch', SRC, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


def c_scan(b):
    p = os.path.join(work, 'scan.jsav')
    open(p, 'wb').write(b)
    r = subprocess.run([tool, 'scan', p], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip()
    return json.loads(r.stdout), None


def scan_matches(b):
    """C scan vs money.scan: every item key for key, the stat bases, the cash stats and the ledger mirrors."""
    ref = M.scan(b)
    got, err = c_scan(b)
    if got is None:
        return False, 'C scan refused: %s' % err
    if got['items'] != ref['items']:
        for a, z in zip(got['items'], ref['items']):
            if a != z:
                return False, 'item differs: C %s / SG %s' % (a, z)
        return False, 'item count differs: C %d / SG %d' % (len(got['items']), len(ref['items']))
    if got['statBases'] != ref['statBases'] or got['statStashBase'] != ref['statStashBase'] or got['statCash'] != ref['statCash']:
        return False, 'stat bases differ'
    if got['ledgerLast'] != ref['ledger_last'] or got['savingsLedger'] != ref['savings']:
        return False, 'ledger mirrors differ'
    pl, gp = ref['pending_ledger'], got['pendingLedger']
    if (pl is None) != (gp is None) or (pl and (gp['active'] != len(pl['active']) or gp['total'] != pl['total']
                                               or gp['maxEntry'] != pl['max_entry'] or gp['owner'] != pl['owner'])):
        return False, 'pending ledger differs'
    return True, ''


# ---------------------------------------------------------------- test variants, built with Save Garage's helpers

def edit_sec(b, sec, fn):
    ents, secs, gaps, head, tail = M._load(b)
    i = M._sec(ents, sec)
    secs[i] = fn(secs[i])
    return M._rebuild(head, ents, secs, gaps, tail, len(b))


def add_box(txt, nth, root_item, box, slot, amounts):
    """A box under the account root_item with a money row per amount (none: an empty box)."""
    v = M._inventory(txt, nth)
    txt, ridx = M._parent_index(txt, nth, v['guid'][v['item'].index(root_item)])
    txt, _, bg = M._add_row(txt, nth, M._inventory(txt, nth), ridx, box, M.BOX_SLOT, 1)
    for a in amounts:
        txt, bidx = M._parent_index(txt, nth, bg)
        txt, _, _ = M._add_row(txt, nth, M._inventory(txt, nth), bidx, M.MONEY_CAT, slot, a)
    return txt


def add_money_rows(txt, nth, box, slot, amounts, kind='bank'):
    v = M._inventory(txt, nth)
    x = next(x for x in M._account(v, kind) if x['box'] == box)
    for a in amounts:
        txt, bidx = M._parent_index(txt, nth, M._inventory(txt, nth)['guid'][x['box_row']])
        txt, _, _ = M._add_row(txt, nth, M._inventory(txt, nth), bidx, M.MONEY_CAT, slot, a)
    return txt


def foreign(full):
    def fn(txt):
        txt = add_box(txt, 0, M.ACCOUNTS['bank'][0], 0xa61b8949, M.joaat('slotid_currency_cash_400000'), [250000 if full else 0])
        txt = add_box(txt, 0, M.ACCOUNTS['bank'][0], 0xcfefdcf1, M.joaat('slotid_currency_cash_5000'), [])
        return txt
    return fn


def extra_rows(txt):
    txt = add_money_rows(txt, 0, 0xdb44180c, 0x33aff5cf, [1000, 0, 2500])
    return add_money_rows(txt, 0, 0x26457c8e, 0x006854cf, [700])


def over_cap_stacks(txt):
    v = M._inventory(txt, 0)
    x = next(x for x in M._account(v, 'bank') if x['box'] == M.STACK_BOX)
    txt, bidx = M._parent_index(txt, 0, v['guid'][x['box_row']])
    return M._add_rows(txt, 0, M._inventory(txt, 0), bidx, M.MONEY_CAT, M.STACK_SLOT, [85000] * 104 + [1234])


def remove(rows_of):
    def fn(txt):
        return M._remove_rows(txt, 0, rows_of(M._inventory(txt, 0)))
    return fn


def empty_bank_rows(v):
    return [r for x in M._account(v, 'bank') for r in x['rows']]


def savings_big_rows(v):
    big = {box for box, _, _ in M.BIG_BOXES}
    return [r for x in M._account(v, 'savings') if x['box'] in big for r in [x['box_row']] + x['rows']]


def savings_money_rows(v):
    return [r for x in M._account(v, 'savings') for r in x['rows']]


def stack_box_rows(v):
    return [r for x in M._account(v, 'bank') if x['box'] == M.STACK_BOX for r in [x['box_row']] + x['rows']]


def pending_rows(v):
    p = M._pending(v)
    return list(p['rows']) if p else []


def stash_box_rows(v):
    s = M._safehouse_box(v)
    return [r for r in [s['box_row']] + s['rows']] if s else []


def mailbox_cash(txt):
    """Uncollected mailbox cash: money under property_storage boxes other than the safehouse box (#619), which a stash
    edit must never touch."""
    v = M._inventory(txt, 0)
    boxes = [r for r in M._children(v, v['item'].index(M.PROPERTY_STORAGE))
             if v['slot'][r] == M.BOX_SLOT and v['item'][r] != M.SAFEHOUSE_BOX]
    for r, amt in zip(boxes[:3], (15000, 777, 20000)):
        txt, bidx = M._parent_index(txt, 0, M._inventory(txt, 0)['guid'][r])
        txt, _, _ = M._add_row(txt, 0, M._inventory(txt, 0), bidx, M.MONEY_CAT, M.CASH_SLOT, amt)
    return txt


def safehouse_cash(amounts):
    def fn(txt):
        v = M._inventory(txt, 0)
        x = M._safehouse_box(v)
        for a in amounts:
            txt, bidx = M._parent_index(txt, 0, M._inventory(txt, 0)['guid'][x['box_row']])
            txt, _, _ = M._add_row(txt, 0, M._inventory(txt, 0), bidx, M.MONEY_CAT, M.CASH_SLOT, a)
        return txt
    return fn


def outside_box(amount, own_first=None):
    """Money in a box under checking that is not in the game's table ('outside'), and optionally an own box whose first
    row is far past the limit (squated, 1.69.0: $4,002,082,972 in the bank)."""
    def fn(txt):
        txt = add_box(txt, 0, M.ACCOUNTS['bank'][0], 0x1badf00d, M.CASH_SLOT, [amount])
        if own_first is not None:
            v = M._inventory(txt, 0)
            x = next(x for x in M._account(v, 'bank') if x['box'] == M.STACK_BOX)
            txt = M._set(txt, M._qty_span(txt, 0), x['money_row'], x['first'], own_first)
        return txt
    return fn


def fewer_tiers(keep):
    """Checking with only its first `keep` own boxes."""
    def fn(txt):
        v = M._inventory(txt, 0)
        gone = set(box for box, _, _ in M.CHECKING_BOXES[keep:])
        rows = [r for x in M._account(v, 'bank') if x['box'] in gone for r in [x['box_row']] + x['rows']]
        return M._remove_rows(txt, 0, rows)
    return fn


def lucia_cash(txt):
    v = M._inventory(txt, 0)
    txt, _, _ = M._add_row(txt, 0, v, v['parent'][0], M.MONEY_CAT, M.CASH_SLOT, 4321)
    return txt


def other_row(txt):
    v = M._inventory(txt, 1)
    txt, _, _ = M._add_row(txt, 1, v, v['parent'][0], M.MONEY_CAT, 0x12345678, 555)
    return txt


def crowd(n_total):
    def fn(txt):
        v = M._inventory(txt, 0)
        add = n_total - v['items_n']
        return M._append(txt, 0, M.K_ITEMS, b','.join(b'%d' % ((k << 4) | 2) for k in range(add)))
    return fn


def ledger_completed(txt):
    """The first two pending-queue entries completed (balance written), as the game leaves paid entries."""
    s = txt.index(b'"%s":[' % M.LEDGER_PENDING.encode())
    for _ in range(2):
        k = txt.find(b'"$0x818f6f6d":-1,', s)
        if k < 0:
            break
        txt = txt[:k] + b'"$0x818f6f6d":777,' + txt[k + len(b'"$0x818f6f6d":-1,'):]
        s = k + 10
    return txt


def ledger_empty_pending(txt):
    s = txt.index(b'"%s":[' % M.LEDGER_PENDING.encode()) + len(b'"%s":[' % M.LEDGER_PENDING.encode())
    e = txt.index(b']', s)
    return txt[:s] + txt[e:]


def variants(b):
    out = [('base', b)]
    inv = M.SEC_INV

    def add(name, fn):
        try:
            out.append((name, fn()))
        except Exception as e:      # a variant this save can't have (no such account)
            print('  (variant %s skipped: %r)' % (name, e))
    add('foreign_full', lambda: edit_sec(b, inv, foreign(True)))
    add('foreign_empty', lambda: edit_sec(b, inv, foreign(False)))
    add('extra_rows', lambda: edit_sec(b, inv, extra_rows))
    add('stacks', lambda: sg_patch(b, [dict(bank_change(b), newValue=bank_item(b)['max'] + 3 * 85000 + 5000, stacks=True)])[0])
    add('over_cap_stacks', lambda: edit_sec(b, inv, over_cap_stacks))
    add('empty_bank', lambda: edit_sec(b, inv, remove(empty_bank_rows)))
    add('savings_missing_boxes', lambda: edit_sec(b, inv, remove(savings_big_rows)))
    add('savings_empty', lambda: edit_sec(b, inv, remove(savings_money_rows)))
    add('no_stack_box', lambda: edit_sec(b, inv, remove(stack_box_rows)))
    add('pending_empty', lambda: edit_sec(b, inv, remove(pending_rows)))
    add('no_stash', lambda: edit_sec(b, inv, remove(stash_box_rows)))
    add('mailbox_cash', lambda: edit_sec(b, inv, mailbox_cash))
    add('mailbox_and_safehouse_cash', lambda: edit_sec(edit_sec(b, inv, mailbox_cash), inv, safehouse_cash([4000])))
    add('safehouse_extra_rows', lambda: edit_sec(b, inv, safehouse_cash([12000, 700, 0, 33])))
    add('safehouse_over_cap', lambda: edit_sec(b, inv, safehouse_cash([25000])))
    add('outside_box', lambda: edit_sec(b, inv, outside_box(30000)))
    add('outside_box_big', lambda: edit_sec(b, inv, outside_box(4002082972)))
    add('own_box_past_ceiling', lambda: edit_sec(b, inv, outside_box(1000, own_first=4002082972)))
    add('tier_standard_only', lambda: edit_sec(b, inv, fewer_tiers(1)))
    add('tier_gold', lambda: edit_sec(b, inv, fewer_tiers(3)))
    add('tier_black', lambda: sg_patch(b, [dict(bank_change(b), newValue=bank_item(b)['value'], tier='black')])[0])
    add('tier_standard_crowded', lambda: edit_sec(edit_sec(b, inv, fewer_tiers(1)), inv, crowd(5791)))
    add('lucia_cash_other', lambda: edit_sec(edit_sec(b, inv, lucia_cash), inv, other_row))
    add('crowded_3790', lambda: edit_sec(b, inv, crowd(3790)))
    add('crowded_5791_empty_bank', lambda: edit_sec(edit_sec(b, inv, remove(empty_bank_rows)), inv, crowd(5791)))
    add('ledger_completed', lambda: edit_sec(b, M.SEC_LEDGER, ledger_completed))
    add('ledger_no_pending_entries', lambda: edit_sec(b, M.SEC_LEDGER, ledger_empty_pending))
    add('foreign_extra_stacks', lambda: sg_patch(edit_sec(edit_sec(b, inv, foreign(True)), inv, extra_rows),
                                                 [dict(bank_change(b), newValue=bank_item(b)['max'] + 2 * 85000, stacks=True)])[0])
    return [(n, x) for n, x in out if x is not None]


def bank_item(b):
    return next(x for x in M.scan(b)['items'] if x['kind'] == 'bank')


def bank_change(b):
    it = bank_item(b)
    return {'inv': it['inv'], 'idx': it['idx'], 'value': it['value']}


# ---------------------------------------------------------------- cases

def ch(it, nv, **kw):
    d = {'inv': it['inv'], 'idx': it['idx'], 'value': it['value'], 'newValue': nv}
    d.update(kw)
    return d


def values_for(it):
    v, mx, ms = it['value'], it.get('max'), it.get('maxStacks')
    vals = {0, 1, 7, v, v + 1, max(v - 1, 0), 2147483647, 2147483648, -1}
    if mx is not None:
        vals |= {mx // 2, max(mx - 1, 0), mx, mx + 1, mx + 12345}
    if ms is not None:
        vals |= {max(ms - 1, 0), ms, ms + 1, (mx + ms) // 2}
    if it['kind'] == 'bank':
        own = it['max']
        vals |= {it['boxMax'], it['boxMax'] + 1, own + 85000, own + 85000 * 5 + 17, own + 85000 * 100, own + 85000 * 101,
                 15000, 14999, 100000, 500001, 1500000}
    if it['kind'] == 'pending':
        c = it['chunkSize']
        vals |= {c, c + 1, c * 3 + 5, c * 99, c * 100, c * 100 + 1, v * 2, v // 2, v + c * 2 + 3}
    if it['kind'] == 'stash':
        vals |= {20000, 20001, 39999, 40000, 100000}
    if it['kind'] == 'bank':
        vals |= {it['value'] + 1, 4002082972 % 2147483647, 2147483647 - 1}
        for t in it.get('tiers', ()):
            vals |= {t['max'], t['max'] - 1, t['max'] + 1}
    if it['kind'] == 'savings':
        vals |= {5000, 4999, 5001, 100000, 100001, 500000, 999999, 1000000}
    return sorted(vals)


def cases_for(b):
    info = M.scan(b)
    items = info['items']
    cases = []
    for it in items:
        for nv in values_for(it):
            cases.append([ch(it, nv)])
            if it['kind'] in ('bank', 'pending') or nv in (0, it['value']):
                cases.append([ch(it, nv, stacks=True)])
            if it['kind'] == 'bank':
                cases.append([ch(it, nv, repair=True)])
                cases.append([ch(it, nv, stacks=True, repair=True)])
        if it['kind'] == 'bank':
            for tn in ('standard', 'silver', 'gold', 'black'):
                for nv in {it['value'], 0, 1, it['max'] + 1, 2147483647}:
                    cases.append([ch(it, nv, tier=tn)])
            for t in it.get('tiers', ()):
                for nv in {0, t['max'], t['max'] - 1, t['max'] + 1, it['value'], it['value'] + 1, it['max'] + 1000}:
                    cases.append([ch(it, nv, tier=t['tier'])])
                    cases.append([ch(it, nv, tier=t['tier'], stacks=True)])
                cases.append([ch(it, it['value'], tier=t['tier'], repair=True)])
                cases.append([ch(it, -1, tier=t['tier'])])
                cases.append([ch(it, 2147483648, tier=t['tier'])])
            cases.append([ch(it, 5, tier='platinum')])
            cases.append([ch(it, 5, tier=3)])
            cases.append([ch(it, 5, tier=['gold'])])
            cases.append([ch(it, 5, tier=None)])
            cases.append([ch(it, it['value'], tier='')])
        else:
            cases.append([ch(it, it['value'], tier='gold')])
            cases.append([ch(it, 5, tier='silver')])
        # the request's own checks
        cases.append([ch(it, it['value'] + 1, stacks=False, repair=False)])
        cases.append([dict(ch(it, 5), value=it['value'] + 1)])                        # stale
        cases.append([dict(ch(it, 5), value=float(it['value']))])                     # 1000.0 == 1000
        cases.append([dict(ch(it, 5), src='garage')])                                 # names no item
        cases.append([dict(ch(it, 5), src='inv')])
        cases.append([ch(it, 1234.5)])                                                # banker's rounding
        cases.append([ch(it, 1235.5)])
        cases.append([ch(it, 0.4)])
        cases.append([ch(it, -0.4)])
        cases.append([ch(it, '5')])
        cases.append([ch(it, None)])
        cases.append([ch(it, True)])
        cases.append([ch(it, 5, stacks='yes')])
        cases.append([ch(it, 5, stacks=None)])
        cases.append([ch(it, 5, repair=1)])
        if it['kind'] != 'bank':
            cases.append([ch(it, 5, repair=True)])
        cases.append([{k: x for k, x in ch(it, 5).items() if k != 'value'}])
        cases.append([{k: x for k, x in ch(it, 5).items() if k != 'newValue'}])
        cases.append([{k: x for k, x in ch(it, 5).items() if k != 'idx'}])
        cases.append([{k: x for k, x in ch(it, 5).items() if k != 'inv'}])
        cases.append([dict(ch(it, 5), idx=it['idx'] + 0.0)])
        cases.append([dict(ch(it, 5), idx=str(it['idx']))])
    cases.append([{'inv': 0, 'idx': 999999, 'value': 0, 'newValue': 1}])
    cases.append([5])
    cases.append([])
    by = {}
    for it in items:
        by.setdefault(it['kind'], []).append(it)
    # several changes in one request
    if items:
        cases.append([ch(it, it.get('max', it['value'] + 1)) for it in items])
        cases.append([ch(it, 0) for it in items])
        cases.append([ch(it, it.get('maxStacks', it.get('max', 3)), stacks=True) for it in items])
        cases.append([ch(it, (it.get('max') or 10) // 3) for it in reversed(items)])
    for kind_a, kind_b in (('cash', 'bank'), ('bank', 'cash'), ('bank', 'pending'), ('pending', 'bank'), ('stash', 'cash'),
                           ('savings', 'bank'), ('stash', 'pending'), ('other', 'bank'), ('cash', 'stash')):
        for a in by.get(kind_a, ()):
            for z in by.get(kind_b, ()):
                cases.append([ch(a, a.get('max', 9) // 2), ch(z, z.get('max', 9) // 3)])
                cases.append([ch(a, 0), ch(z, z.get('maxStacks', z.get('max', 9)), stacks=True)])
                cases.append([ch(a, a['value'] + 3), ch(z, z['value'] - 3 if z['value'] >= 3 else 3)])
    for it in items:                                    # the same item twice in one request
        cases.append([ch(it, 3), ch(it, 9)])
        cases.append([ch(it, it['value']), ch(it, 1)])
    for it in by.get('bank', ()):
        cases.append([ch(it, it['value'], repair=True), ch(it, it['max'] // 2, repair=True)])
        for p in by.get('pending', ()):
            cases.append([ch(p, p['value'] + p['chunkSize'] * 5), ch(it, it['maxStacks'], stacks=True, repair=True)])
            cases.append([ch(it, 0), ch(p, 0)])
    return cases


def chains_for(b):
    """(first, second): second is built on Save Garage's result of first, from the scan of that result."""
    info = M.scan(b)
    by = {}
    for it in info['items']:
        by.setdefault(it['kind'], []).append(it)
    out = []
    for it in by.get('bank', ()):
        out.append(([ch(it, it['max'] + 85000 * 7 + 11, stacks=True)], lambda i: [ch(i, 5)], 'bank'))
        out.append(([ch(it, it['max'] + 85000 * 7 + 11, stacks=True)], lambda i: [ch(i, i['max'] + 85000 * 3, stacks=True)], 'bank'))
        out.append(([ch(it, it['max'] + 85000 * 2, stacks=True)], lambda i: [ch(i, i['maxStacks'], stacks=True)], 'bank'))
        out.append(([ch(it, 0)], lambda i: [ch(i, i['max'])], 'bank'))
        out.append(([ch(it, it['value'], repair=True)], lambda i: [ch(i, i['max'] - 1, repair=True)], 'bank'))
    for it in by.get('pending', ()):
        out.append(([ch(it, it['value'] + 5)], lambda i: [ch(i, i['value'] + i['chunkSize'] * 3 + 1)], 'pending'))
        out.append(([ch(it, it['value'] + 5)], lambda i: [ch(i, i['value'] + 1)], 'pending'))
        out.append(([ch(it, 0)], lambda i: [ch(i, 123456)], 'pending'))
        out.append(([ch(it, 0)], lambda i: [ch(i, 0)], 'pending'))
        out.append(([ch(it, 1)], lambda i: [ch(i, i['max'], stacks=True)], 'pending'))
        out.append(([ch(it, it['chunkSize'] * 120, stacks=True)], lambda i: [ch(i, i['value'] + 7)], 'pending'))
        out.append(([ch(it, 7)], lambda i: [ch(i, 3)], 'pending'))
    for it in by.get('bank', ()):
        for t in it.get('tiers', ())[:1]:
            out.append(([ch(it, t['max'], tier=t['tier'])], lambda i: [ch(i, 5)], 'bank'))
            out.append(([ch(it, t['max'], tier=t['tier'])], lambda i: [ch(i, i['max'], stacks=True)], 'bank'))
            out.append(([ch(it, it['value'], tier=t['tier'])], lambda i: [ch(i, i['max'])], 'bank'))
    for it in by.get('stash', ()):
        out.append(([ch(it, 55555)], lambda i: [ch(i, 12345)], 'stash'))
        out.append(([ch(it, 55555)], lambda i: [ch(i, i['max'])], 'stash'))
        out.append(([ch(it, 0)], lambda i: [ch(i, 20000)], 'stash'))
    for it in by.get('savings', ()):
        out.append(([ch(it, 3)], lambda i: [ch(i, i['max'])], 'savings'))
        out.append(([ch(it, it['max'])], lambda i: [ch(i, 4999)], 'savings'))
    for it in by.get('cash', ()):
        out.append(([ch(it, 3)], lambda i: [ch(i, 20000)], 'cash'))
    return out


def find(b, kind, inv):
    return next((x for x in M.scan(b)['items'] if x['kind'] == kind and x['inv'] == inv), None)


def run_case(b, changes):
    ref, rerr = sg_patch(b, changes)
    got, cerr = c_patch(b, changes)
    if ref is None:
        return got is None and cerr.split(':')[0] == rerr, 'both refuse (%s / %s)' % (rerr, cerr), None
    if got is None:
        return False, 'C refused: %s (SG wrote it)' % cerr, ref
    return got == ref, '' if got == ref else 'bytes differ', ref


failed = total = refused = 0
for path in saves:
    base = open(path, 'rb').read()
    name = os.path.basename(path)
    for vname, b in variants(base):
        if only and vname not in only:
            continue
        total += 1
        ok, detail = scan_matches(b)
        if not ok:
            failed += 1
            print('FAIL %s/%s scan: %s' % (name, vname, detail))
        n0 = total
        for changes in cases_for(b):
            total += 1
            ok, detail, _ = run_case(b, changes)
            refused += detail.startswith('both refuse')
            if verbose:
                print('  %s %s' % ('ok  ' if ok else 'FAIL', json.dumps(changes)[:200]), detail)
            if not ok:
                failed += 1
                print('FAIL %s/%s: %s (%s)' % (name, vname, json.dumps(changes)[:300], detail))
        for first, second, kind in chains_for(b):
            mid, err = sg_patch(b, first)
            if mid is None:
                continue
            total += 1
            ok, detail = scan_matches(mid)
            it = find(mid, kind, first[0]['inv'])
            if not ok or it is None:
                failed += not ok
                if not ok:
                    print('FAIL %s/%s chain scan: %s' % (name, vname, detail))
                continue
            changes = second(it)
            ok, detail, _ = run_case(mid, changes)
            refused += detail.startswith('both refuse')
            if not ok:
                failed += 1
                print('FAIL %s/%s chain: %s then %s (%s)' % (name, vname, json.dumps(first), json.dumps(changes), detail))
        print('%s/%s: %d cases' % (name, vname, total - n0 + 1))
print('%d/%d passed (%d where both refuse)' % (total - failed, total, refused))
sys.exit(1 if failed else 0)
