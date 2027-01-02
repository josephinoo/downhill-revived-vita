"""Draws the pages of the Vita's How to Play screen (port/vita/gxm_render.c) as 960 x 544 pictures: each page plain and
with every step lit, guide_pages.h (what part of a page each step lights, and for how long), and controls-dark.png /
controls-light.png for README.md.

    python port/vita/guide/draw.py OUT          needs rsvg-convert, ImageMagick and the Geist font (OFL)
    python port/vita/guide/draw.py port/vita/guide/pages       what the package holds

PS Vita drawing adapted from PSV Layout by Tokyoship, Wikimedia Commons, CC BY 3.0 (port/vita/guide/psv_layout.svg).
Changes: colors, callout lines, rear touchpad view, step highlights and labels added."""
import copy
import html
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

BACK, CARD, CARD_LIT, LINE, TEXT, DIM, ACCENT = '#12161d', '#1b212b', '#233146', '#3a4453', '#f2f5f8', '#8f9bab', '#ffb000'
ON_ACCENT, WIRE, WIRE_DIM, LEADER, SHELL = '#1a1300', '#edf2f7', '#7b8899', '#98a6b8', '#171d26'

# Element IDs in psv_layout.svg (1100 x 500) belonging to each highlightable control.
PSV_CONTROL = {
    'L': ('path6365-5',),
    'R': ('path6365',),
    'up': ('path6104', 'path7070-3'),
    'down': ('path6104-13', 'path7070-4'),
    'left': ('path6104-5', 'path7070'),
    'right': ('path6104-23', 'path7070-2'),
    'left stick': ('path6244', 'path6248'),
    'right stick': ('path6244-6', 'path6248-3'),
    'triangle': ('path6204-60', 'path7104'),
    'circle': ('path6204-6', 'path7110'),
    'cross': ('path6204-3', 'path7112', 'path7114'),
    'square': ('path6204', 'rect7108'),
    'START': ('path6274-9-6', 'path3478', 'path4248', 'path4252', 'path4254', 'path4256', 'path4248-4'),
    'SELECT': ('path6274-9', 'path3478-1', 'path4248-4-3', 'path4250-1-8', 'path4250-1-4', 'path4250-1-4-4', 'path4250-1-4-3-2', 'path4250-1-4-38', 'path5474'),
}
# Outer shell paths reused for the rear touchpad view so front and back share identical proportions.
PSV_REAR_SHELL = {'path6365-5', 'path6365', 'path6320-1', 'path3779-4-7-1', 'path6320-1-6'}
PSV_FILLED_ON_LIT = {
    'path6104', 'path6104-13', 'path6104-5', 'path6104-23',
    'path6204-60', 'path6204-6', 'path6204-3', 'path6204',
    'path6244', 'path6244-6', 'path6274-9', 'path6274-9-6',
}
PSV_INNER_ON_LIT = {
    'path7070-3', 'path7070-4', 'path7070', 'path7070-2',
    'path7104', 'path7110', 'path7112', 'path7114', 'rect7108',
    'path6248', 'path6248-3',
    'path3478', 'path4248', 'path4252', 'path4254', 'path4256', 'path4248-4',
    'path3478-1', 'path4248-4-3', 'path4250-1-8', 'path4250-1-4', 'path4250-1-4-4', 'path4250-1-4-3-2', 'path4250-1-4-38', 'path5474',
}
PSV_PATH_TO_CONTROL = {eid: name for name, ids in PSV_CONTROL.items() for eid in ids}
PSV_NS = '{http://www.w3.org/2000/svg}'
PSV_SOURCE = None


def load_psv():
    global PSV_SOURCE
    if PSV_SOURCE is None:
        root = ET.parse(Path(__file__).parent / 'psv_layout.svg').getroot()
        PSV_SOURCE = [el for el in root if el.tag in (f'{PSV_NS}path', f'{PSV_NS}rect', f'{PSV_NS}g')]
    return PSV_SOURCE


def recolor_style(style, stroke, fill_val, width=None):
    parts = {}
    for item in style.split(';'):
        if ':' in item:
            k, v = item.split(':', 1)
            parts[k.strip()] = v.strip()
    parts.pop('filter', None)
    if parts.get('stroke', 'none') != 'none':
        parts['stroke'] = stroke
    if parts.get('fill', 'none') != 'none':
        parts['fill'] = fill_val
    if width is not None:
        parts['stroke-width'] = str(width)
    return ';'.join(f'{k}:{v}' for k, v in parts.items())


def render_psv_elements(on=(), back=False, wire=WIRE, wire_dim=WIRE_DIM, body_fill=SHELL):
    """Recolor psv_layout.svg elements into clean inline SVG markup inside the 1100 x 500 view."""
    lit_names = set(on)
    if 'dpad' in lit_names:
        lit_names |= {'up', 'down', 'left', 'right'}
    out = []
    # Lit shoulder fills sit behind the body stroke so L/R glow cleanly like solid triggers.
    if not back:
        for name, d in (
            ('L', 'M240.18,24.88 C183.70,24.88 144.85,42.47 118.02,69.30 C149.73,68.96 176.39,65.40 187.00,62.39 C215.99,52.76 219.95,28.31 236.59,24.80 Z'),
            ('R', 'M863.56,25.12 C920.04,25.12 956.06,43.63 982.89,70.46 C951.19,70.12 924.58,66.55 913.88,63.44 C884.90,53.82 880.94,29.36 864.29,25.85 Z'),
        ):
            if name in lit_names:
                out.append(f'<path d="{d}" fill="{ACCENT}" stroke="{ACCENT}" stroke-width="3.5" stroke-linejoin="round"/>')
    for src in load_psv():
        eid = src.get('id', '')
        if back and eid not in PSV_REAR_SHELL:
            continue
        el = copy.deepcopy(src)
        ctrl = PSV_PATH_TO_CONTROL.get(eid)
        is_lit = (not back) and (ctrl in lit_names)
        for node in el.iter():
            # Strip inkscape/sodipodi namespace attributes and strip ns prefix from tags.
            node.tag = node.tag.split('}', 1)[-1]
            for attr in list(node.attrib):
                if attr.startswith('{'):
                    del node.attrib[attr]
            nid = node.get('id', '')
            st = node.get('style', '')
            if not st:
                continue
            if nid == 'path3779-4-7-1':
                node.set('style', f'fill:{body_fill};stroke:{wire};stroke-width:3.4;stroke-linejoin:round')
            elif nid in ('path6320-1', 'path6320-1-6', 'path4406', 'path4408'):
                node.set('style', recolor_style(st, wire_dim, 'none', 2.4))
            elif nid in ('path6365-5', 'path6365'):
                c = ACCENT if is_lit else (wire_dim if back else wire)
                node.set('style', recolor_style(st, c, 'none', 4.0 if is_lit else 3.2))
            elif nid == 'path7112':
                node.set('style', f'fill:none;stroke:{ON_ACCENT if is_lit else wire};stroke-width:3.2;stroke-linecap:round')
            elif nid == 'path7114':
                node.set('style', f'fill:none;stroke:{ON_ACCENT if is_lit else wire};stroke-width:3.2;stroke-linecap:round')
            elif is_lit and nid in PSV_FILLED_ON_LIT:
                node.set('style', f'fill:{ACCENT};stroke:{ACCENT};stroke-width:3.2;stroke-linejoin:round')
            elif is_lit and nid in PSV_INNER_ON_LIT:
                w = 1.6 if nid in PSV_CONTROL['START'] + PSV_CONTROL['SELECT'] else 3.0
                node.set('style', recolor_style(st, ON_ACCENT, ON_ACCENT, w))
            else:
                # Preserve original stroke widths on scaled child groups (bezels, sticks, speakers).
                s_col = wire_dim if nid == 'path7142' else wire
                node.set('style', recolor_style(st, s_col, wire))
        out.append(ET.tostring(el, encoding='unicode'))
    return ''.join(out)


def text(x, y, s, size=18, fill=TEXT, weight=500, anchor='start', extra=''):
    return f'<text x="{x}" y="{y}" font-family="Geist" font-size="{size}" font-weight="{weight}" fill="{fill}" text-anchor="{anchor}"{extra}>{html.escape(str(s))}</text>'


SHAPE = {'triangle': '<path d="M0-5.4 5.2 3.7H-5.2Z"/>', 'circle': '<circle r="4.8"/>', 'square': '<rect x="-4.4" y="-4.4" width="8.8" height="8.8"/>',
         'cross': '<path d="M-4.3-4.3 4.3 4.3M4.3-4.3-4.3 4.3"/>'}


def face(name, x, y, r, lit, stroke=1.0):
    return (f'<circle cx="{x}" cy="{y}" r="{r}" fill="{ACCENT if lit else SHELL}" stroke="{ACCENT if lit else WIRE}" stroke-width="{stroke}"/>'
            f'<g transform="translate({x} {y}) scale({r / 9.4})" fill="none" stroke="{ON_ACCENT if lit else WIRE}" stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round">{SHAPE[name]}</g>')


def vita(x, y, width, on=(), back=False, theme='game'):
    """The PS Vita `width` wide, adapted from PSV_Layout.svg (1100 x 500)."""
    if theme == 'light':
        wire, wire_dim, body_fill, pad_fill, zone_fill = '#1b222c', '#647285', 'none', '#f3f5f8', '#e6ebf1'
        zone_text = '#1b222c'
    elif theme == 'dark':
        wire, wire_dim, body_fill, pad_fill, zone_fill = '#f2f5f8', '#98a6b8', 'none', 'rgba(18,22,29,0.28)', 'rgba(242,245,248,0.10)'
        zone_text = '#f2f5f8'
    else:
        wire, wire_dim, body_fill, pad_fill, zone_fill = WIRE, WIRE_DIM, SHELL, '#0d1118', '#1d2532'
        zone_text = WIRE
    o = [f'<g transform="translate({x:.2f} {y:.2f}) scale({width / 1100:.6f})">']
    o.append(render_psv_elements(on, back, wire, wire_dim, body_fill))
    if back:
        # Rear grip ovals + central rear touchpad with the four active quarters (L1, R1, L3, R3).
        for gx in (152, 948):
            o.append(f'<ellipse cx="{gx}" cy="248" rx="52" ry="104" fill="none" stroke="{wire}" stroke-width="3.2"/>'
                     f'<ellipse cx="{gx}" cy="248" rx="40" ry="90" fill="none" stroke="{wire_dim}" stroke-width="1.8"/>')
        o.append(f'<rect x="252" y="68" width="596" height="356" rx="28" fill="{pad_fill}" stroke="{wire}" stroke-width="3.4"/>')
        o.append(f'<rect x="264" y="80" width="572" height="332" rx="20" fill="none" stroke="{wire_dim}" stroke-width="1.6"/>')
        for name, cx, cy in (('L1', 280, 96), ('R1', 596, 96), ('L3', 280, 264), ('R3', 596, 264)):
            lit = name in on
            o.append(f'<rect x="{cx}" y="{cy}" width="224" height="132" rx="18" fill="{ACCENT if lit else zone_fill}" '
                     f'stroke="{ACCENT if lit else wire}" stroke-width="3.0"/>'
                     + text(cx + 112, cy + 84, name, 54, ON_ACCENT if lit else zone_text, 700, 'middle'))
    return ''.join(o) + '</g>'


# The rider: joints on the bike (y up, wheels of 15 at x -25 and 25), as a pictogram of round strokes
POSES = {   # hip, shoulder, head, elbow, hand, knee, foot
    'ride': ((-13, 41), (6, 60), (13, 71), (14, 47), (18, 39), (2, 34), (1, 13)),
    'low': ((-20, 32), (3, 45), (13, 53), (6, 35), (18, 39), (3, 30), (1, 13)),
    'air': ((-16, 42), (5, 57), (13, 67), (8, 45), (18, 39), (1, 34), (1, 13)),
    'superman': ((-24, 55), (3, 55), (14, 61), (11, 46), (18, 39), (-44, 57), (-62, 61)),
    'sprint': ((-10, 45), (12, 59), (21, 68), (13, 46), (18, 39), (6, 37), (3, 11)),
    'punch': ((-13, 41), (6, 60), (12, 72), (22, 63), (39, 65), (2, 34), (1, 13)),
    'kick': ((-13, 41), (3, 59), (7, 71), (12, 47), (18, 39), (6, 45), (31, 33)),
    'brake': ((-24, 37), (-3, 53), (4, 64), (8, 46), (18, 39), (-4, 32), (1, 13)),
}


def rider(x, y, scale, pose, turn=0, lit=True):
    """The bike's wheels touch (x, y); turned about its middle, nose up above 0."""
    hip, shoulder, head, elbow, hand, knee, foot = POSES[pose]
    p = lambda *points: ' '.join(f'{a},{-b}' for a, b in points)
    man, bike, tyre = (TEXT, ACCENT, '#c8d0da') if lit else ('#7f8b9b', '#66707f', '#4f5968')
    wheel = ''.join(f'<circle cx="{w}" cy="-15" r="13.6" fill="none" stroke="{tyre}" stroke-width="3.2"/><circle cx="{w}" cy="-15" r="2.2" fill="{tyre}"/>' for w in (-25, 25))
    far = f'<polyline points="{p(hip, (knee[0] - 5, knee[1] - 3), (-3, 17))}" stroke-width="6" opacity=".45"/>' if pose != 'superman' else ''
    return (f'<g transform="translate({x} {y}) scale({scale}) translate(0 -24) rotate({-turn}) translate(0 24)" fill="none" stroke-linecap="round" stroke-linejoin="round">{wheel}'
            f'<g stroke="{man}">{far}</g>'
            f'<g stroke="{bike}" stroke-width="3.4"><polyline points="{p((-25, 15), (-10, 32), (13, 34), (0, 14), (-25, 15))}"/><polyline points="{p((0, 14), (-11, 36))}"/><polyline points="{p((25, 15), (13, 39), (19, 40))}"/><polyline points="{p((-16, 37), (-6, 36))}" stroke-width="4.4"/></g>'
            f'<g stroke="{man}"><polyline points="{p(hip, knee, foot)}" stroke-width="7"/><polyline points="{p(foot, (foot[0] + 5, foot[1]))}" stroke-width="5"/>'
            f'<polyline points="{p(hip, shoulder)}" stroke-width="10.5"/><polyline points="{p(shoulder, elbow, hand)}" stroke-width="5.6"/></g>'
            f'<circle cx="{head[0]}" cy="{-head[1]}" r="7.6" fill="{man}"/><path d="M{head[0] + 3} {-head[1] - 5}L{head[0] + 12} {-head[1] - 4}" stroke="{man}" stroke-width="3"/></g>')


MOVES = [
    ('Bunny hop', 'Hold R to charge, let go to jump.', [
        ('Ride', 'Pick up speed', 'ride', 0, 0, ('cross',), 0, 60),
        ('Hold R', 'The rider gets low', 'low', 0, 0, ('R',), 0, 75),
        ('Let go', 'The bike jumps', 'air', 34, 12, (), 0, 75),
        ('Land', 'Keep it level', 'ride', 0, 0, (), 0, 60)]),
    ('Tricks', 'In the air: L, R and the upper corners of the rear panel, alone or together. Add Triangle for superstyle.', [
        ('Hold R', 'Get low', 'low', 0, 0, ('R',), 0, 60),
        ('Let go', 'Up you go', 'air', 34, 12, (), 0, 50),
        ('Touch L1 + R1', 'Superman, on the back', 'superman', 38, 6, ('L1', 'R1'), 1, 90),
        ('Let go early', 'Before you land', 'ride', 0, 0, (), 0, 60)]),
    ('Flip', 'Wind it up while you hold R, then let go.', [
        ('Hold R + Up', 'D-pad or left stick', 'low', 0, 0, ('R', 'up'), 0, 70),
        ('Hold R + Down', 'Without letting go of R', 'low', 0, 0, ('R', 'down'), 0, 70),
        ('Let go', 'The bike goes over', 'air', 62, 170, (), 0, 80),
        ('Land', 'Wheels down', 'ride', 0, 0, (), 0, 60)]),
    ('Sprint', 'Two ways to go flat out.', [
        ('Press X', 'Once', 'ride', 0, 0, ('cross',), 0, 40),
        ('X again, hold', 'Sprint', 'sprint', 0, 0, ('cross',), 0, 100),
        ('Or touch R3', 'Lower right corner, on the back', 'sprint', 0, 0, ('R3',), 1, 100)]),
    ('Powerslide', 'Slide the back wheel through tight turns.', [
        ('Tap Right', 'Or Left, to turn left', 'ride', 0, 0, ('right',), 0, 40),
        ('Right again, hold', 'Powerslide', 'low', 0, -7, ('right',), 0, 100),
        ('Or touch L3', 'Lower left corner, on the back', 'low', 0, -7, ('L3',), 1, 100)]),
    ('Combat and brake', 'Hit the rival on the side they ride.', [
        ('Square', 'Combat, on your left', 'punch', 0, 0, ('square',), 0, 80),
        ('Circle', 'Combat, on your right', 'kick', 0, 0, ('circle',), 0, 80),
        ('Triangle', 'Brake', 'brake', 0, -5, ('triangle',), 0, 80)]),
]
NAMES = ['Buttons', 'Rear panel'] + [m[0] for m in MOVES]


def frame(page):
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" width="960" height="544"><rect width="960" height="544" fill="{BACK}"/>']
    o.append(text(40, 50, 'CONTROLS', 14, DIM, 600, extra=' letter-spacing="1.2"') + text(40, 82, NAMES[page], 30, TEXT, 700))
    for i in range(len(NAMES)):
        w = 26 if i == page else 8
        x = 920 - (len(NAMES) - 1 - i) * 16 - 8 - (18 if i <= page else 0)
        o.append(f'<rect x="{x}" y="60" width="{w}" height="8" rx="4" fill="{ACCENT if i == page else LINE}"/>')
    o.append(f'<path d="M40 500H920" stroke="{LINE}"/>')
    o.append(f'<path d="M50 516 42 522 50 528ZM62 516 70 522 62 528Z" fill="{TEXT}"/>' + text(82, 528, 'Next page', 16, DIM))
    o.append(face('triangle', 860, 522, 10, False, 1.3) + text(920, 528, 'Back', 16, DIM, 500, 'end'))
    return o


# Place PSV_Layout.svg (1100 x 500, body 51..1050 x 24..476) centered on 960 x 544.
VX, VY, VW = 212, 148, 536
def at(sx, sy): return VX + sx * VW / 1100, VY + sy * VW / 1100


def palette(theme):
    if theme == 'light':
        return dict(text='#141a22', dim='#576475', leader='#637286', casing='none', divider='#d0d7de')
    if theme == 'dark':
        return dict(text='#f2f5f8', dim='#b3bfce', leader='#a8b5c6', casing='none', divider='#303846')
    return dict(text=TEXT, dim=DIM, leader=LEADER, casing=BACK, divider=LINE)


def leader(side, y, tag, title, sub, pts, lit, line_tag=False, theme='game'):
    """Minimal callout without boxes: crisp leader line, button tag, bold label."""
    pal = palette(theme)
    stroke = ACCENT if lit else pal['leader']
    p = ' '.join(f'{a:.1f},{b:.1f}' for a, b in pts)
    o = ''
    if pal['casing'] != 'none':
        o += f'<polyline points="{p}" fill="none" stroke="{pal["casing"]}" stroke-width="5.5" stroke-linejoin="round" stroke-linecap="round"/>'
    o += (f'<polyline points="{p}" fill="none" stroke="{stroke}" stroke-width="{2.6 if lit else 1.8}" stroke-linejoin="round" stroke-linecap="round"/>'
          f'<circle cx="{pts[-1][0]:.1f}" cy="{pts[-1][1]:.1f}" r="{3.6 if lit else 2.6}" fill="{stroke}"/>')
    tx, anchor = (208, 'end') if side == 'left' else (750, 'start')
    t_col = ACCENT if lit else pal['text']
    d_col = (TEXT if lit else pal['dim']) if theme == 'game' else pal['dim']
    tag_col = ACCENT if lit else pal['dim']
    if tag and line_tag:
        o += text(218 if side == 'left' else 740, y - 7, tag, 11.5, tag_col, 700,
                  'start' if side == 'left' else 'end', ' letter-spacing="0.8"')
    if tag and not line_tag:
        o += text(tx, y - 7, tag, 11.5, tag_col, 700, anchor, ' letter-spacing="0.8"')
        o += text(tx, y + 12, title, 18, t_col, 700, anchor)
        if sub:
            o += text(tx, y + 29, sub, 13, d_col, 500, anchor)
    else:
        o += text(tx, y + (2 if sub else 6), title, 18, t_col, 700, anchor)
        if sub:
            o += text(tx, y + 19, sub, 13, d_col, 500, anchor)
    return o


def front_specs():
    """Front callouts routed to psv_layout.svg coordinates. Non-crossing so lit rects stay isolated."""
    lx, rx = 216, 742
    ex_l, ey_l = at(178, 37)
    ex_dp, ey_dp = at(95, 174.5)
    ex_ls, ey_ls = at(141, 296.4)
    ex_r, ey_r = at(922, 37)
    ex_tr, ey_tr = at(972, 122)
    ex_ci, ey_ci = at(1023, 176.4)
    ex_cr, ey_cr = at(978, 218.8)
    ex_sq, ey_sq = at(912.3, 197)
    ex_rs, ey_rs = at(966, 297.8)
    ex_st, ey_st = at(968.9, 398)
    ex_se, ey_se = at(914.7, 398)
    return [
        ('L', 'left', 130, 'L', True, 'Tricks', '', [(lx, 130), (272, 130), (ex_l, ey_l)]),
        ('dpad', 'left', ey_dp, 'D-PAD', False, 'Steer & lean', '', [(lx, ey_dp), (ex_dp, ey_dp)]),
        ('left stick', 'left', ey_ls, 'LEFT STICK', False, 'Steer & lean', '', [(lx, ey_ls), (ex_ls, ey_ls)]),
        ('R', 'right', 130, 'R', True, 'Bunny hop', 'Hold, release', [(rx, 130), (688, 130), (ex_r, ey_r)]),
        ('triangle', 'right', 194, '', False, 'Brake & tweak', '', [(rx, 194), (700, 194), (ex_tr, ey_tr)]),
        ('circle', 'right', 228, '', False, 'Combat right', '', [(rx, 228), (718, 228), (ex_ci, ey_ci)]),
        ('cross', 'right', 260, '', False, 'Pedal', '2x sprint', [(rx, 260), (696, 260), (ex_cr, ey_cr)]),
        ('square', 'right', 300, '', False, 'Combat left', '', [(rx, 300), (734, 300), (722, 270), (ex_sq, 270), (ex_sq, ey_sq)]),
        ('right stick', 'right', 344, 'RIGHT STICK', False, 'Pedal, brake', 'Combat left / right', [(rx, 344), (710, 344), (710, ey_rs), (ex_rs, ey_rs)]),
        ('START', 'right', 402, 'START', True, 'Pause', '', [(rx, 402), (ex_st, 402), (ex_st, ey_st)]),
        ('SELECT', 'right', 442, 'SELECT', True, 'Camera', '2x bail out', [(rx, 442), (ex_se, 442), (ex_se, ey_se)]),
    ]


def rear_specs():
    lx, rx = 216, 742
    ex_l1, ey_l1 = at(280, 162)
    ex_l3, ey_l3 = at(280, 330)
    ex_r1, ey_r1 = at(820, 162)
    ex_r3, ey_r3 = at(820, 330)
    return [
        ('L1', 'left', ey_l1, 'L1 · UPPER LEFT', False, 'Tricks', '', [(lx, ey_l1), (ex_l1, ey_l1)]),
        ('L3', 'left', ey_l3, 'L3 · LOWER LEFT', False, 'Powerslide', '', [(lx, ey_l3), (ex_l3, ey_l3)]),
        ('R1', 'right', ey_r1, 'R1 · UPPER RIGHT', False, 'Tricks', '', [(rx, ey_r1), (ex_r1, ey_r1)]),
        ('R3', 'right', ey_r3, 'R3 · LOWER RIGHT', False, 'Sprint', '', [(rx, ey_r3), (ex_r3, ey_r3)]),
    ]


def buttons(lit, theme='game'):
    all_on = ('L', 'R', 'dpad', 'left stick', 'right stick', 'SELECT', 'START', 'triangle', 'circle', 'square', 'cross')
    o = [vita(VX, VY, VW, all_on if lit else (), False, theme)]
    for name, side, y, tag, line_tag, title, sub, pts in front_specs():
        o.append(leader(side, y, tag, title, sub, pts, lit, line_tag, theme))
    return o


def rear(lit, theme='game'):
    pal = palette(theme)
    o = [vita(VX, VY, VW, ('L1', 'L3', 'R1', 'R3') if lit else (), True, theme)]
    for name, side, y, tag, line_tag, title, sub, pts in rear_specs():
        o.append(leader(side, y, tag, title, sub, pts, lit, line_tag, theme))
    o.append(text(480, 424, 'Left is your left hand, as you hold the console.', 16, pal['text'], 500, 'middle'))
    o.append(text(480, 450, 'The center strips between them do nothing: rest your fingers there.', 16, pal['dim'], 500, 'middle'))
    return o


def move(n, lit):
    _, lead, steps = MOVES[n]
    o, gap = [text(40, 112, lead, 16, DIM)], 16
    w = (880 - gap * (len(steps) - 1)) / len(steps)
    for i, (title, sub, pose, lift, turn, on, back, _) in enumerate(steps):
        x, y, h = 40 + i * (w + gap), 132, 350
        o.append(f'<clipPath id="c{i}"><rect x="{x}" y="{y}" width="{w}" height="168" rx="10"/></clipPath>')
        o.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="10" fill="{CARD_LIT if lit else CARD}"/>')
        o.append(f'<g clip-path="url(#c{i})"><rect x="{x}" y="{y}" width="{w}" height="168" fill="{"#2c405c" if lit else "#1f2733"}"/>'
                 f'<path d="M{x} {y + 128}L{x + w * .3} {y + 78}L{x + w * .52} {y + 112}L{x + w * .74} {y + 66}L{x + w} {y + 118}V{y + 168}H{x}Z" fill="{"#354c6b" if lit else "#252e3b"}"/>'
                 f'<rect x="{x}" y="{y + 148}" width="{w}" height="20" fill="{"#4a3d2c" if lit else "#2d2c2c"}"/></g>')
        cx = x + w / 2
        if lift: o.append(f'<ellipse cx="{cx}" cy="{y + 150}" rx="{34}" ry="3.5" fill="#000" opacity=".35"/>')
        o.append(rider(cx, y + 149 - lift, 1.32, pose, turn, lit))
        o.append(f'<circle cx="{x + 22}" cy="{y + 22}" r="13" fill="{ACCENT if lit else LINE}"/>' + text(x + 22, y + 27.5, i + 1, 15, ON_ACCENT if lit else TEXT, 700, 'middle'))
        o.append(vita(cx - 94, y + 178, 188, on if lit else (), bool(back)))
        o.append(text(cx, y + 298, title, 18, ACCENT if lit else TEXT, 700, 'middle') + text(cx, y + 322, sub, 13.5, TEXT if lit else DIM, 500, 'middle'))
        o.append(f'<rect x="{x + 1}" y="{y + 1}" width="{w - 2}" height="{h - 2}" rx="9" fill="none" stroke="{ACCENT if lit else LINE}" stroke-width="{2 if lit else 1}"/>')
    return o


# Bounds of each control inside psv_layout.svg (1100 x 500) for step highlighting.
PRESSED = {
    'L': [(114, 20, 130, 53)],
    'R': [(858, 20, 130, 53)],
    'dpad': [(90, 116, 118, 117)],
    'left stick': [(137, 258, 78, 78)],
    'right stick': [(892, 259, 78, 78)],
    'SELECT': [(890, 372, 49, 28)],
    'START': [(944, 372, 49, 28)],
    'triangle': [(935, 111, 46, 46)],
    'circle': [(980, 153, 46, 46)],
    'cross': [(935, 195, 46, 46)],
    'square': [(889, 153, 46, 46)],
    'L1': [(274, 90, 236, 144)],
    'R1': [(590, 90, 236, 144)],
    'L3': [(274, 258, 236, 144)],
    'R3': [(590, 258, 236, 144)],
}


def console(name):
    return [(*at(x, y), w * VW / 1100, h * VW / 1100) for x, y, w, h in PRESSED[name]]


def label_box(side, y, tag, line_tag, sub):
    top = y - (21 if tag else 15)
    bot = y + (35 if (tag and not line_tag and sub) else 25 if sub else 18 if (tag and not line_tag) else 14)
    if side == 'left':
        x0, x1 = 40, (240 if line_tag else 214)
    else:
        x0, x1 = (686 if line_tag else 744), 936
    return (x0, top, x1 - x0, bot - top)


def steps(page):
    """What of the lit picture each step shows, (x, y, w, h), and its fields."""
    if page > 1:
        items = MOVES[page - 2][2]
        w = (880 - 16 * (len(items) - 1)) / len(items)
        return [(s[-1], [(38 + i * (w + 16), 130, w + 4, 354)]) for i, s in enumerate(items)]
    out = []
    for name, side, y, tag, line_tag, _, sub, pts in front_specs() if page == 0 else rear_specs():
        areas = [label_box(side, y, tag, line_tag, sub)]
        for (a, b), (c, d) in zip(pts, pts[1:]):
            areas.append((min(a, c) - 4, min(b, d) - 4, abs(a - c) + 8, abs(b - d) + 8))
        areas.extend(console(name))
        out.append((100, areas))
    return out


def readme_svg(theme):
    """Transparent Front + Rear controls diagram for README.md (dark or light theme)."""
    pal = palette(theme)
    defs = ('<defs><filter id="sh" x="-10%" y="-10%" width="120%" height="120%">'
            '<feDropShadow dx="0" dy="1.5" stdDeviation="2.0" flood-color="#000" flood-opacity="0.7"/></filter></defs>'
            if theme == 'dark' else '')
    wrap = ' filter="url(#sh)"' if theme == 'dark' else ''
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="960" height="836">{defs}<g{wrap}>'
            + text(40, 42, 'PS VITA CONTROLS', 13, pal['dim'], 600, extra=' letter-spacing="1.4"')
            + text(40, 72, 'Front buttons', 26, pal['text'], 700)
            + '<g transform="translate(0 -12)">' + ''.join(buttons(0, theme)) + '</g>'
            + f'<path d="M40 462H920" stroke="{pal["divider"]}"/>'
            + text(40, 504, 'Rear touch panel', 26, pal['text'], 700)
            + '<g transform="translate(0 356)">' + ''.join(rear(0, theme)) + '</g>'
            + '</g></svg>')


def header():
    all_steps = [steps(p) for p in range(len(NAMES))]
    assert all(len(page) <= 12 for page in all_steps), 'exceeds GUIDE_STEPS'
    max_areas = max(len(areas) for page in all_steps for _, areas in page)
    rows = []
    for page in all_steps:
        rows.append('    {' + ', '.join('{%d, {%s}}' % (fields, ', '.join('{%d, %d, %d, %d}' % tuple(round(v) for v in a) for a in areas)) for fields, areas in page) + '},')
    return ('/* Written by port/vita/guide/draw.py; do not edit. The How to Play pages: each step\'s time (1/60 s) and the parts of\n'
            '   the lit picture it shows, x, y, w, h. */\nenum { GUIDE_PAGES = %d, GUIDE_STEPS = 12, GUIDE_AREAS = %d };\n'
            'static const struct { short fields; short area[GUIDE_AREAS][4]; } guide_step[GUIDE_PAGES][GUIDE_STEPS] = {\n%s\n};\n' % (len(NAMES), max_areas, '\n'.join(rows)))


def render_svgs(svgs, png8=True):
    jobs = [subprocess.Popen(['rsvg-convert', s, '-o', s.with_suffix('.png')]) for s in svgs]
    if any(j.wait() for j in jobs):
        sys.exit('rsvg-convert failed')
    for svg in svgs:
        picture = svg.with_suffix('.png')
        if png8:
            subprocess.run(['magick', picture, '-strip', '+dither', '-colors', '256', f'PNG8:{picture}'], check=True)
        else:
            subprocess.run(['magick', picture, '-strip', f'PNG:{picture}'], check=True)
        svg.unlink()


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    svgs = []
    for page in range(len(NAMES)):
        for lit in (0, 1):
            art = buttons(lit) if page == 0 else rear(lit) if page == 1 else move(page - 2, lit)
            svg = out / f'{page}{"ab"[lit]}.svg'
            svg.write_text(''.join(frame(page) + art) + '</svg>')
            svgs.append(svg)
    render_svgs(svgs, png8=True)
    readme_svgs = []
    for theme in ('dark', 'light'):
        svg = Path(__file__).parent / f'controls-{theme}.svg'
        svg.write_text(readme_svg(theme))
        readme_svgs.append(svg)
    render_svgs(readme_svgs, png8=False)
    (Path(__file__).parents[1] / 'guide_pages.h').write_text(header())


if __name__ == '__main__':
    main()
