#!/usr/bin/env python3
"""Builds "All Objects.h4c": a Large two-level test scenario with one of every placeable
adventure-map object (every non-decorative adv_object resource), laid out in rows by type.

Nothing is invented byte by byte: every object record is copied from a map the original editor
wrote. The engine's own parser (H4_PARSE_TRACE) gives where each record starts in the shipped
maps; an object type that is placed on some map is copied from its shortest record there (the
one with the fewest custom settings), and any other resource of the same major type gets that
template with its own name, minor and sub type. Only the position (and a neutral owner) changes.

The header, the players and the two heroes come from testinghall.h4c (the Sorcerer with every
spell for red, the Barbarian for the second player). The ground is flat grass, with a lake band
for the water objects; the underground is flat subterranean ground.

usage: make_all_objects_map.py <runtime dir> [<output .h4c>]
"""
import gzip
import os
import re
import struct
import subprocess
import sys

DIMENSION = 228  # Large; the elevation block per level is the fixed size the game uses for it
ELEVATION_BYTES = {76: 3117, 152: 12009, 228: 26677, 304: 47121}
GRASS_TILE = bytes.fromhex('0100000000000008000000')
WATER_TILE = bytes.fromhex('0000000000000008000000')
UNDERGROUND_TILE = bytes.fromhex('0800000000000008000000')
NEUTRAL = 6

# The map editor's major type ids (H4Constants.H4MajorType); an adv_object resource stores an
# older numbering, so the id written into the map comes from here, keyed by the type's name.
MAJOR_IDS = {
    'abandoned_mine': 0, 'academy': 2, 'arena': 3, 'artifact': 4, 'artifact_pile': 5, 'blacksmith': 6, 'blattner_stone': 7,
    'border_gate': 8, 'border_guard': 9, 'bridge': 10, 'buoy': 11, 'campfire': 12, 'carryover_hero': 13, 'cartographer': 14,
    'chain': 15, 'clover_field': 16, 'coliseum': 17, 'conservatory': 18, 'corpse': 19, 'creature_bank': 20, 'creature_dwelling': 21,
    'decorative': 22, 'deletion_marker': 23, 'dolphin_school': 24, 'event_trigger': 25, 'eye_of_the_magi': 27, 'faerie_ring': 28,
    'ferry': 29, 'flotsam': 30, 'fountain': 31, 'garrison': 32, 'gateway': 33, 'hut_of_the_magi': 34, 'idol_of_fortune': 35,
    'keymaster_tent': 37, 'lighthouse': 38, 'magic_gem': 39, 'mana_recharger': 40, 'material_pile': 41, 'medicine_wagon': 42,
    'mercenary_camp': 43, 'mine': 44, 'movement_booster': 45, 'nothing': 46, 'obelisk': 47, 'obelisk_marker': 48, 'ocean_bottle': 49,
    'outpost': 50, 'oyster': 51, 'pandoras_box': 52, 'path_arrow': 53, 'pathfinder': 54, 'port': 55, 'prison': 56, 'quest_gate': 57,
    'quest_guard': 58, 'rainbow': 59, 'random_artifact': 60, 'random_creature_dwelling': 61, 'random_conservatory': 62,
    'random_material_pile': 63, 'random_monster': 64, 'random_potion': 65, 'random_random_monster': 66, 'random_shrine': 67,
    'random_staff': 68, 'random_teacher': 69, 'random_temple': 70, 'random_tome': 71, 'random_town': 72,
    'random_weekly_material_generator': 73, 'sacred_grove': 74, 'sanctuary': 75, 'school': 76, 'seers_hut': 77, 'selection_ring': 78,
    'shipwreck_survivor': 80, 'shipyard': 81, 'shrine': 82, 'sign': 83, 'sphinx': 84, 'subterranean_gate': 86, 'system_object': 87,
    'tavern': 88, 'teacher': 89, 'teleporter_entrance': 90, 'teleporter_exit': 91, 'temple': 92, 'tower': 94, 'town': 95,
    'trading_post': 96, 'training_grounds': 97, 'treasure': 98, 'tree_of_knowledge': 99, 'vein': 100, 'victory_flag': 101,
    'weekly_material_generator': 102, 'windmill': 103, 'whirlpool': 104,
}
# Not map objects: scenery, loose artifacts (the inventory tests cover those), path arrows, the
# editor's markers, campaign-only heroes; and the types the editor has no id for at all
# (exhausted mines, stagecoaches, kelp beds - 9x9 placeholder footprints, never placeable).
SKIPPED_MAJORS = {'decorative', 'system_object', 'path_arrow', 'nothing', 'artifact', 'bridge', 'victory_flag', 'selection_ring', 'ship',
                  'event_trigger', 'deletion_marker', 'obelisk_marker', 'carryover_hero'}
WATER_MAJORS = {'buoy', 'dolphin_school', 'ferry', 'flotsam', 'oyster', 'ocean_bottle', 'shipwreck_survivor', 'whirlpool', 'port'}
SHORE_MAJORS = {'shipyard', 'lighthouse'}


def s16(text):
    data = text.encode('latin1')
    return struct.pack('<H', len(data)) + data


def read_s16(data, offset):
    length = struct.unpack_from('<H', data, offset)[0]
    return data[offset + 2:offset + 2 + length], offset + 2 + length


def run_engine(runtime, *args, env=None):
    exe = os.path.join(runtime, 'homm4engine.exe')
    full_env = dict(os.environ, SDL_WINDOW_ACTIVATE_WHEN_SHOWN='0', **(env or {}))
    return subprocess.run([exe, *args], cwd=runtime, capture_output=True, text=True, errors='replace', env=full_env)


def load_scenario(path):
    data = open(path, 'rb').read()
    return gzip.decompress(data[15:])


class Record:
    """One placed object record: 13 bytes of position, then (non-army) its name properties and
    the type's own settings."""

    def __init__(self, data, army):
        self.data = data
        self.army = army
        if army:
            return
        offset = 13
        name, offset = read_s16(data, offset)
        self.unk, self.major_id = struct.unpack_from('<HH', data, offset)
        major, offset = read_s16(data, offset + 4)
        self.minor_id = struct.unpack_from('<H', data, offset)[0]
        minor, offset = read_s16(data, offset + 2)
        self.sub_id = struct.unpack_from('<H', data, offset)[0]
        sub, offset = read_s16(data, offset + 2)
        self.editable = struct.unpack_from('<H', data, offset)[0]
        self.extra = data[offset + 2:]
        self.name, self.major, self.minor, self.sub = (s.decode('latin1') for s in (name, major, minor, sub))

    def build(self, row, col, level, name=None, major_id=None, minor=None, sub=None):
        """The record placed at (row, col, level), optionally renamed to another resource."""
        if self.army:
            return struct.pack('<iii', row, col, level) + self.data[12:]
        minor_id, minor_text = minor if minor is not None else (self.minor_id, self.minor)
        sub_id, sub_text = sub if sub is not None else (self.sub_id, self.sub)
        return (struct.pack('<iiiB', row, col, level, 0) + s16(name or self.name) + struct.pack('<HH', self.unk, self.major_id if major_id is None else major_id)
                + s16(self.major) + struct.pack('<H', minor_id) + s16(minor_text) + struct.pack('<H', sub_id) + s16(sub_text)
                + struct.pack('<H', self.editable) + neutral_settings(self.major.lower(), self.extra))


def neutral_settings(major, extra):
    """The type's settings with an unowned owner, where the type stores one."""
    if major in ('mine', 'garrison') and extra[0] != NEUTRAL:
        return bytes([NEUTRAL]) + extra[2:]  # an owned one also stores its can-remove-creatures flag
    if 'creature_dwelling' in major and 'random' not in major or 'weekly_material' in major or major in ('windmill', 'lighthouse', 'shipyard'):
        return bytes([NEUTRAL]) + extra[1:]
    if major in ('town', 'outpost'):
        return extra[:52] + bytes([NEUTRAL]) + extra[53:]  # after the two spell masks and the castle info's lead short
    return extra


def harvest(runtime, maps):
    """Every placed object record in the given maps, cut at the starts the engine's parse trace
    reports (the last record of a map, which runs into the terrain, is left out)."""
    records = {}
    for path in maps:
        trace = run_engine(runtime, '--parse-map', path, env={'H4_PARSE_TRACE': '1'}).stderr
        plain = load_scenario(os.path.join(runtime, path))
        starts = [(len(plain) - int(m.group(1)) - 13, m.group(2) is not None)
                  for m in re.finditer(r'^object \d+ at -?\d+,-?\d+ left (\d+)( army)?$', trace, re.M)]
        records[path] = [Record(plain[a:b], army) for (a, army), (b, _) in zip(starts, starts[1:])]
    return records


def catalog(runtime):
    """Every adv_object resource: name -> (height, width, major, minor)."""
    out = run_engine(runtime, '--list-footprints', 'adv_object.').stdout
    result = {}
    for line in out.splitlines():
        m = re.match(r'^(\d+)x(\d+) ([^/ ]*)/(\S*)  adv_object\.(.*)\.h4d  blocked:', line)
        if m:
            result[m.group(5)] = (int(m.group(1)), int(m.group(2)), m.group(3), m.group(4))
    return result


def resource_types(runtime, name, major):
    """The minor and sub type (id, text) stored in an adv_object resource after its major type."""
    out = os.path.join(runtime, '_all_objects_resource.bin')
    run_engine(runtime, '--dump-raw-resource', 'adv_object.' + name + '.h4d', out)
    data = open(out, 'rb').read()
    os.remove(out)
    if data[:2] == b'\x1f\x8b':
        data = gzip.decompress(data)
    key = s16(major)
    at = data.find(key)
    while at >= 0:
        offset = at + len(key)
        minor_id = struct.unpack_from('<H', data, offset)[0]
        minor, offset = read_s16(data, offset + 2)
        sub_id = struct.unpack_from('<H', data, offset)[0]
        sub, _ = read_s16(data, offset + 2)
        if all(32 <= c < 127 for c in minor + sub):
            return (minor_id, minor.decode()), (sub_id, sub.decode())
        at = data.find(key, at + 1)
    raise RuntimeError('no type fields in adv_object.' + name)


def diamond_rows(size):
    """Zero-based [first, last] column of every tile row, from the order the file stores tiles."""
    order = []
    data_len = (size + 2) * (size // 2)
    row, col, row_length, processed, i = 1, size // 2, 2, 0, 1
    while i < data_len:
        order.append((row, col))
        i += 1
        col += 1
        processed += 1
        if processed != row_length:
            continue
        processed = 0
        row += 1
        row_length += 2
        col = size // 2 - row_length // 2 + 1
        if row_length <= size:
            continue
        row_length = size
        col += 1
        i -= 1  # the file's loop leaves here without counting this tile, so the next row starts one later
        break
    while i < data_len:
        order.append((row, col))
        i += 1
        col += 1
        processed += 1
        if processed == row_length:
            row += 1
            processed = 0
            row_length -= 2
            col = size // 2 - row_length // 2 + 1
    spans = {}
    for r, c in order:
        lo, hi = spans.get(r - 1, (c - 1, c - 1))
        spans[r - 1] = (min(lo, c - 1), max(hi, c - 1))
    return order, spans


def layout(items, spans, first_row, gap):
    """Shelf packing inside the diamond: each shelf is a band of rows as tall as its tallest
    object, objects left to right with `gap` free tiles around each. Returns the positions and
    the first row after the last shelf."""
    placed = []
    row = first_row
    pending = list(items)
    while pending:
        height = pending[0][1]
        band = range(row, row + height)
        if band[-1] not in spans:
            raise RuntimeError('the map is too small for every object')
        lo = max(spans[r][0] for r in band) + gap
        hi = min(spans[r][1] for r in band) - gap
        col = lo
        shelf_height = 0
        while pending and col + pending[0][2] - 1 <= hi and all(r in spans for r in range(row, row + pending[0][1])):
            item = pending.pop(0)
            placed.append((item, row, col))
            col += item[2] + gap
            shelf_height = max(shelf_height, item[1])
        if shelf_height == 0:
            row += 1
            continue
        row += shelf_height + gap
    return placed, row


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    runtime = os.path.abspath(sys.argv[1])
    output = sys.argv[2] if len(sys.argv) > 2 else os.path.join(runtime, 'MAPS', 'All Objects.h4c')
    maps_dir = os.path.join(runtime, 'MAPS')
    maps = sorted(os.path.relpath(os.path.join(d, f), runtime) for d, _, fs in os.walk(maps_dir, followlinks=True) for f in fs
                  if f.lower().endswith('.h4c') and os.path.abspath(os.path.join(d, f)) != os.path.abspath(output))

    print('Tracing %d maps...' % len(maps))
    records = harvest(runtime, maps)
    by_name, by_kind, by_major = {}, {}, {}
    for path in maps:
        for record in records[path]:
            if record.army:
                continue
            for table, key in ((by_name, record.name.lower()), (by_kind, (record.major.lower(), record.minor.lower())), (by_major, record.major.lower())):
                if key not in table or len(record.extra) < len(table[key].extra):
                    table[key] = record

    resources = catalog(runtime)
    wanted = sorted(((name, info) for name, info in resources.items() if info[2] not in SKIPPED_MAJORS and info[2] in MAJOR_IDS),
                    key=lambda item: (item[1][2], item[0]))
    left_out = sorted(name for name, info in resources.items() if info[2] not in SKIPPED_MAJORS and info[2] not in MAJOR_IDS)
    print('%d objects to place; left out (no editor type): %d' % (len(wanted), len(left_out)))

    # Templates for the major types no map places: an outpost is a town record; a random
    # conservatory takes a conservatory's (which, written without settings, carries none);
    # an artifact pile has no settings at all.
    fallback = {'outpost': 'town', 'random_conservatory': 'conservatory'}
    objects = []  # (name, height, width, major, builder)
    for name, (height, width, major, minor_name) in wanted:
        if name in by_name:
            record = by_name[name]
            objects.append((name, height, width, major, lambda r, c, l, rec=record: rec.build(r, c, l)))
            continue
        # The same kind (a war institute's skills, a keymaster's colour) where some map places one.
        template = by_kind.get((major, minor_name.lower())) or by_major.get(major) or by_major.get(fallback.get(major, ''))
        minor, sub = resource_types(runtime, name, major)
        if template is None:  # a type with no settings: build its record from scratch
            template = Record(struct.pack('<iiiB', 0, 0, 0, 0) + s16(name) + struct.pack('<HH', 0, MAJOR_IDS[major]) + s16(major)
                              + struct.pack('<H', minor[0]) + s16(minor[1]) + struct.pack('<H', sub[0]) + s16(sub[1]) + struct.pack('<H', 4), False)
        template_major = template.major
        if template_major.lower() != major:
            template = Record(template.build(0, 0, 0), False)
            template.major = major
        objects.append((name, height, width, major,
                        lambda r, c, l, t=template, n=name, m=major, mi=minor, su=sub: t.build(r, c, l, name=n, major_id=MAJOR_IDS[m], minor=mi, sub=su)))

    order, spans = diamond_rows(DIMENSION)
    land = [o for o in objects if o[3] not in WATER_MAJORS and o[3] not in SHORE_MAJORS
            and not o[0].endswith(' water') and 'ocean' not in o[0]]
    shore = [o for o in objects if o[3] in SHORE_MAJORS]
    water = [o for o in objects if o not in land and o not in shore]

    first_row = 14  # the heroes start in the corridor above
    placed, row = layout(land, spans, first_row, 2)
    # The shipyards and lighthouse on the last land shelf, bottom-aligned with the lake's shore.
    shore_height = max(o[1] for o in shore)
    shore_placed, row = layout(shore, spans, row, 2)
    shore_placed = [(item, r + shore_height - item[1], c) for item, r, c in shore_placed]
    lake_top = row - 2
    water_placed, row = layout(water, spans, lake_top + 2, 2)
    lake_bottom = row - 1
    placed += shore_placed + water_placed
    print('Placed %d objects in rows %d-%d (lake %d-%d) of %d' % (len(placed), first_row, row, lake_top, lake_bottom, DIMENSION))

    # The donor: testinghall's header (players, teams, rules) and its two heroes.
    donor_path = os.path.join('MAPS', 'testinghall.h4c')
    donor = load_scenario(os.path.join(runtime, donor_path))
    donor_records = records[donor_path]
    trace = run_engine(runtime, '--parse-map', donor_path, env={'H4_PARSE_TRACE': '1'}).stderr
    first_object = len(donor) - int(re.search(r'^object 0 at -?\d+,-?\d+ left (\d+)', trace, re.M).group(1)) - 13
    # Owned armies whose first combat slot holds a hero (position, lead short, owner, slots' lead short, slot 0).
    heroes = [r for r in donor_records if r.army and r.data[15] < NEUTRAL and r.data[18] == 1]
    num_players = donor[11]
    title_at = 12 + 5 * num_players
    _, after_title = read_s16(donor, title_at)
    _, after_desc = read_s16(donor, after_title + 1)
    header = (struct.pack('<HHHB', *struct.unpack_from('<HH', donor, 0), DIMENSION, 2) + donor[7:title_at] + s16('All Objects')
              + donor[after_title:after_title + 1]
              + s16('One of every adventure-map object, in rows by type, with a lake for the water objects. Red starts with an all-spell Sorcerer.')
              + donor[after_desc:first_object - 4])  # up to its own object count

    body = []
    centre = DIMENSION // 2
    for i, hero in enumerate(heroes):
        body.append(hero.build(first_row - 4, centre - 2 + 4 * i, 0))
    for (name, height, width, major, build), r, c in placed:
        body.append(build(r, c, 0))
        if major == 'subterranean_gate':
            body.append(build(r, c, 1))  # its way back up
    objects_block = struct.pack('<I', len(body)) + b''.join(body)

    surface = b''.join(WATER_TILE if lake_top <= r - 1 <= lake_bottom else GRASS_TILE for r, c in order)
    underground = UNDERGROUND_TILE * len(order)
    elevation = bytes(ELEVATION_BYTES[DIMENSION]) * 2
    plain = header + objects_block + surface + underground + elevation

    with open(output, 'wb') as out:
        out.write(b'H4CAMPAIGN' + struct.pack('<IB', 22, 0) + gzip.compress(plain, 9))
    check = run_engine(runtime, '--parse-map', os.path.relpath(output, runtime))
    print(check.stdout.splitlines()[0] if check.returncode == 0 else 'PARSE FAILED: ' + check.stderr.strip())
    print('Wrote', output)
    return 0 if check.returncode == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
