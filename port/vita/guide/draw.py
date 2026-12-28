"""Draws the pages of the Vita's How to Play screen (port/vita/guide.c) as 960 x 544 pictures: each page plain and
with every step lit, and guide_pages.h: what part of a page each step lights, and for how long.

    python port/vita/guide/draw.py OUT          needs rsvg-convert, ImageMagick and the Geist font (OFL)
    python port/vita/guide/draw.py port/vita/guide/pages       what the package holds

All of the art is drawn here; the console's from its measures (182 x 83.5 mm)."""
import subprocess
import sys
from pathlib import Path

BACK, CARD, CARD_LIT, LINE, TEXT, DIM, ACCENT = '#12161d', '#1b212b', '#233146', '#3a4453', '#f2f5f8', '#8f9bab', '#ffb000'
ON_ACCENT = '#1a1300'


def text(x, y, s, size=18, fill=TEXT, weight=500, anchor='start'):
    return f'<text x="{x}" y="{y}" font-family="Geist" font-size="{size}" font-weight="{weight}" fill="{fill}" text-anchor="{anchor}">{s}</text>'


SHAPE = {'triangle': '<path d="M0-5.6 5.4 3.8H-5.4Z"/>', 'circle': '<circle r="4.9"/>', 'square': '<rect x="-4.5" y="-4.5" width="9" height="9"/>',
         'cross': '<path d="M-4.4-4.4 4.4 4.4M4.4-4.4-4.4 4.4"/>'}


def face(name, x, y, r, lit):
    return (f'<circle cx="{x}" cy="{y}" r="{r}" fill="{ACCENT if lit else "url(#key)"}" stroke="#05070a" stroke-width=".5"/>'
            f'<g transform="translate({x} {y}) scale({r / 9.5})" fill="none" stroke="{ON_ACCENT if lit else "#dfe6ee"}" stroke-width="1.7" stroke-linejoin="round" stroke-linecap="round">{SHAPE[name]}</g>')


BODY = 'M36 0H146C150 0 151 3.4 155 4.4C171 8 182 23 182 42C182 62 169 78.5 151 82.2C148 83 147 83.5 144 83.5H38C35 83.5 34 83 31 82.2C13 78.5 0 62 0 42C0 23 11 8 27 4.4C31 3.4 32 0 36 0Z'


def vita(x, y, width, on=(), back=False):
    """The console `width` wide; on: names of what is pressed."""
    o = [f'<g transform="translate({x} {y}) scale({width / 182})">']
    for name, mirror in (('L', ''), ('R', 'translate(182 0) scale(-1 1)')):
        lit = name in on
        o.append(f'<path transform="{mirror}" d="M6 17C10 8 19 1 30-2.2C33-3 35-2.4 36 0L30 8Z" fill="{ACCENT if lit else "#4a5362"}" stroke="#05070a" stroke-width=".5"/>')
    o.append(f'<path d="{BODY}" fill="url(#rim)"/><path d="{BODY}" transform="translate(1.6 1.5) scale(.9824 .964)" fill="url(#shell)"/>')
    if back:
        o.append('<rect x="38" y="8" width="106" height="57" rx="5" fill="#0b0e13" stroke="#39424f" stroke-width=".6"/>')
        for name, cx, cy in (('L1', 41, 11), ('R1', 101, 11), ('L3', 41, 41), ('R3', 101, 41)):
            lit = name in on
            o.append(f'<rect x="{cx}" y="{cy}" width="40" height="21" rx="3.5" fill="{ACCENT if lit else "#2a323e"}"/>'
                     + text(cx + 20, cy + 14, name, 10, ON_ACCENT if lit else '#c3ccd8', 700, 'middle'))
        o.append('<ellipse cx="20" cy="38" rx="9" ry="17" fill="#0f1319"/><ellipse cx="162" cy="38" rx="9" ry="17" fill="#0f1319"/>')
    else:
        o.append('<rect x="35" y="8.5" width="112" height="65" rx="1.6" fill="#06080b"/><rect x="36" y="9.5" width="110" height="63" fill="url(#glass)"/>')
        o.append('<circle cx="19" cy="24" r="13.4" fill="#0d1016"/><circle cx="163" cy="24" r="13.4" fill="#0d1016"/>')
        for name, turn in (('up', 0), ('right', 90), ('down', 180), ('left', 270)):
            lit = name in on or 'dpad' in on
            o.append(f'<path transform="translate(19 24) rotate({turn})" d="M-3.3-10.6Q-3.3-11.6-2.3-11.6H2.3Q3.3-11.6 3.3-10.6V-5.2L0-1.9L-3.3-5.2Z" fill="{ACCENT if lit else "url(#key)"}" stroke="#05070a" stroke-width=".4"/>')
        for name, fx, fy in (('triangle', 163, 15.6), ('circle', 171.4, 24), ('cross', 163, 32.4), ('square', 154.6, 24)):
            o.append(face(name, fx, fy, 4.3, name in on))
        for name, sx in (('left stick', 21), ('right stick', 161)):
            lit = name in on
            o.append(f'<circle cx="{sx}" cy="48" r="8.4" fill="#07090d" stroke="#39424f" stroke-width=".6"/><circle cx="{sx}" cy="47.6" r="6.2" fill="{ACCENT if lit else "url(#key)"}"/>'
                     f'<circle cx="{sx}" cy="47.6" r="4.2" fill="{"#e09a00" if lit else "#2b323d"}"/>')
        for name, sx in (('SELECT', 155), ('START', 166)):
            o.append(f'<rect x="{sx}" y="62" width="7.4" height="3.6" rx="1.8" fill="{ACCENT if name in on else "#4a5362"}"/>')
        o.append('<circle cx="23" cy="64" r="2.8" fill="#2b323d"/>')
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


# ---- the pages: (key, title, lead, items); a diagram's items are callouts, a move's are steps ----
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
DEFS = ('<defs><linearGradient id="rim" x2="0" y2="1"><stop stop-color="#8a95a5"/><stop offset=".5" stop-color="#4b5564"/><stop offset="1" stop-color="#6d7888"/></linearGradient>'
        '<linearGradient id="shell" x2="0" y2="1"><stop stop-color="#262d38"/><stop offset="1" stop-color="#151a22"/></linearGradient>'
        '<linearGradient id="glass" x2="1" y2="1"><stop stop-color="#1c2735"/><stop offset=".45" stop-color="#0c1118"/><stop offset="1" stop-color="#0a0e14"/></linearGradient>'
        '<linearGradient id="key" x2="0" y2="1"><stop stop-color="#59636f"/><stop offset="1" stop-color="#39424e"/></linearGradient></defs>')


def frame(page):
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" width="960" height="544">{DEFS}<rect width="960" height="544" fill="{BACK}"/>']
    o.append(text(40, 50, 'CONTROLS', 14, DIM, 600) + text(40, 82, NAMES[page], 30, TEXT, 700))
    for i in range(len(NAMES)):   # where this page is among them
        w = 26 if i == page else 8
        x = 920 - (len(NAMES) - 1 - i) * 16 - 8 - (18 if i <= page else 0) + (18 if i == page else 0) * 0
        o.append(f'<rect x="{x}" y="60" width="{w}" height="8" rx="4" fill="{ACCENT if i == page else LINE}"/>')
    o.append(f'<path d="M40 500H920" stroke="{LINE}"/>')
    o.append(f'<path d="M50 516 42 522 50 528ZM62 516 70 522 62 528Z" fill="{TEXT}"/>' + text(82, 528, 'Next page', 16, DIM))
    o.append(face('triangle', 860, 522, 10, False) + text(920, 528, 'Back', 16, DIM, 500, 'end'))
    return o


def callout(x, y, w, title, sub, line, lit, icon=''):
    o = f'<rect x="{x}" y="{y}" width="{w}" height="58" rx="8" fill="{CARD_LIT if lit else CARD}" stroke="{ACCENT if lit else LINE}" stroke-width="{2 if lit else 1}"/>'
    o += text(x + 14, y + 25, title, 17, ACCENT if lit else TEXT, 700) + text(x + 14, y + 45, sub, 13.5, TEXT if lit else DIM)
    pts, tone = ' '.join(f'{a},{b}' for a, b in line), ACCENT if lit else '#6b7686'
    return o + f'<polyline points="{pts}" fill="none" stroke="{tone}" stroke-width="{2.5 if lit else 1.5}"/><circle cx="{line[-1][0]}" cy="{line[-1][1]}" r="{4 if lit else 3}" fill="{tone}"/>'


VX, VY, VW = 250, 150, 460
def at(mx, my): return VX + mx * VW / 182, VY + my * VW / 182


FRONT = [   # what is lit, card, words, line's ends on the console
    ('L', (40, 112), 'L', 'Tricks', (10, 9)),
    ('dpad', (40, 192), 'D-pad', 'Steer and lean', (7.4, 24)),
    ('left stick', (40, 272), 'Left stick', 'Steer and lean', (12.6, 48)),
    ('R', (740, 112), 'R', 'Bunny hop: hold, let go', (172, 9)),
    ('right stick', (740, 354), 'Right stick', 'Pedal, brake, combat', (169.4, 48)),
    ('SELECT', (364, 416), 'SELECT', 'Camera. 2x: bail out', (158.7, 66)),
    ('START', (556, 416), 'START', 'Pause', (169.7, 66)),
]
KEYS = [('triangle', 'Brake, superstyle'), ('circle', 'Combat right'), ('square', 'Combat left'), ('cross', 'Pedal, 2x: sprint')]


def buttons(lit):
    o = [vita(VX, VY, VW, ('L', 'R', 'dpad', 'left stick', 'right stick', 'SELECT', 'START', 'triangle', 'circle', 'square', 'cross') if lit else ())]
    for name, (x, y), title, sub, (mx, my) in FRONT:
        ex, ey = at(mx, my)
        w = 180
        if y > 400:
            line = [(ex, y), (ex, ey)] if name == 'START' else [(x + 150, y), (x + 150, y - 22), (ex, y - 22), (ex, ey)]
        elif name == 'right stick': line = [(x, y + 29), (x - 12, y + 29), (x - 12, ey), (ex, ey)]
        elif x < 300: line = [(x + w, y + 29), (ex - 14 if ey != y + 29 else ex, y + 29), (ex, ey)]
        else: line = [(x, y + 29), (ex + 14, y + 29), (ex, ey)]
        LINES[name] = line
        o.append(callout(x, y, w, title, sub, line, lit))
    x, y = 740, 192
    ex, ey = at(176.5, 24)
    o.append(f'<rect x="{x}" y="{y}" width="180" height="140" rx="8" fill="{CARD}" stroke="{LINE}"/><polyline points="{x},{ey} {ex},{ey}" stroke="#6b7686" stroke-width="1.5"/>')
    for i, (name, words) in enumerate(KEYS):
        o.append(face(name, x + 22, y + 22 + i * 32, 10, lit) + text(x + 40, y + 27 + i * 32, words, 13.5 if i == 3 else 15, ACCENT if lit else TEXT, 600))
    return o


REAR = [
    ('L1', (40, 170), 'L1 upper left', 'Tricks', (41, 21)),
    ('L3', (40, 256), 'L3 lower left', 'Powerslide', (41, 51)),
    ('R1', (740, 170), 'R1 upper right', 'Tricks', (141, 21)),
    ('R3', (740, 256), 'R3 lower right', 'Sprint', (141, 51)),
]


def rear(lit):
    o = [vita(VX, VY, VW, ('L1', 'L3', 'R1', 'R3') if lit else (), True)]
    for name, (x, y), title, sub, (mx, my) in REAR:
        ex, ey = at(mx, my)
        line = [(x + 180 if x < 300 else x, y + 29), (ex + (-30 if x < 300 else 30), y + 29), (ex, ey)]
        LINES[name] = line
        o.append(callout(x, y, 180, title, sub, line, lit))
    o.append(text(480, 412, 'Left is your left hand, as you hold the console.', 16, TEXT, 500, 'middle'))
    o.append(text(480, 438, 'The dark strips between them do nothing: rest your fingers there.', 16, DIM, 500, 'middle'))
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
        o.append(vita(cx - 84, y + 184, 168, on if lit else (), bool(back)))
        o.append(text(cx, y + 298, title, 18, ACCENT if lit else TEXT, 700, 'middle') + text(cx, y + 322, sub, 13.5, TEXT if lit else DIM, 500, 'middle'))
        o.append(f'<rect x="{x + 1}" y="{y + 1}" width="{w - 2}" height="{h - 2}" rx="9" fill="none" stroke="{ACCENT if lit else LINE}" stroke-width="{2 if lit else 1}"/>')
    return o


LINES = {}
PRESSED = {   # where a control is on the console, mm: x, y, w, h
    'L': (4, -4, 34, 16), 'R': (144, -4, 34, 16), 'dpad': (6.5, 20, 25, 8), 'dpad 2': (15, 12, 8, 24.4), 'left stick': (12, 39, 18, 18), 'right stick': (152, 39, 18, 18),
    'SELECT': (154, 61, 9.4, 6), 'START': (165, 61, 9.4, 6), 'triangle': (158.4, 11, 9.2, 9), 'circle': (167.6, 19.4, 8.6, 9.2),
    'cross': (158.4, 28, 9.2, 9), 'square': (149.8, 19.4, 8.6, 9.2), 'L1': (40, 10, 42, 23), 'R1': (100, 10, 42, 23), 'L3': (40, 40, 42, 23), 'R3': (100, 40, 42, 23)}


def steps(page):
    """What of the lit picture each step shows, (x, y, w, h), and its fields."""
    if page > 1:
        items = MOVES[page - 2][2]
        w = (880 - 16 * (len(items) - 1)) / len(items)
        return [(s[-1], [(38 + i * (w + 16), 130, w + 4, 354)]) for i, s in enumerate(items)]
    out = []
    for name, (x, y), *_ in FRONT if page == 0 else REAR:
        line, areas = LINES[name], [(x - 2, y - 2, 184, 62)]
        for (a, b), (c, d) in zip(line, line[1:]):
            areas.append((min(a, c) - 5, min(b, d) - 5, abs(a - c) + 10, abs(b - d) + 10))
        out.append((100, areas + [console(n) for n in (name, name + ' 2') if n in PRESSED]))
    if page == 0:
        out[4:4] = [(100, [(746, 198 + i * 32, 170, 32), console(name)]) for i, (name, _) in enumerate(KEYS)]
    return out


def console(name):
    x, y, w, h = PRESSED[name]
    return (*at(x, y), w * VW / 182, h * VW / 182)


def header():
    rows = []
    for page in range(len(NAMES)):
        rows.append('    {' + ', '.join('{%d, {%s}}' % (fields, ', '.join('{%d, %d, %d, %d}' % tuple(round(v) for v in a) for a in areas)) for fields, areas in steps(page)) + '},')
    return ('/* Written by port/vita/guide/draw.py; do not edit. The How to Play pages: each step\'s time (1/60 s) and the parts of\n'
            '   the lit picture it shows, x, y, w, h. */\nenum { GUIDE_PAGES = %d, GUIDE_STEPS = 12, GUIDE_AREAS = 6 };\n'
            'static const struct { short fields; short area[GUIDE_AREAS][4]; } guide_step[GUIDE_PAGES][GUIDE_STEPS] = {\n%s\n};\n' % (len(NAMES), '\n'.join(rows)))


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    jobs = []
    for page in range(len(NAMES)):
        for lit in (0, 1):
            art = buttons(lit) if page == 0 else rear(lit) if page == 1 else move(page - 2, lit)
            svg = out / f'{page}{"ab"[lit]}.svg'
            svg.write_text(''.join(frame(page) + art) + '</svg>')
            jobs.append(subprocess.Popen(['rsvg-convert', svg, '-o', svg.with_suffix('.png')]))
    if any(j.wait() for j in jobs):
        sys.exit('rsvg-convert failed')
    for picture in out.glob('*.png'):   # 8 bits a pixel
        subprocess.run(['magick', picture, '-strip', '+dither', '-colors', '256', f'PNG8:{picture}'], check=True)
        picture.with_suffix('.svg').unlink()
    (Path(__file__).parents[1] / 'guide_pages.h').write_text(header())


if __name__ == '__main__':
    main()
