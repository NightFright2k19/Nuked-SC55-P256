# -*- coding: utf-8 -*-
# Nuked SC-55 P256 Patcher (issue #44): a window around p256_builder.py for Windows, Linux and macOS.
# Releases freeze this file with PyInstaller into one executable per system, with the ROM-less
# templates inside (.github/workflows/build.yml). It calls the same functions as p256_builder.py,
# so both always produce byte-identical plugins.
# * ROM files are searched in the patcher's folder (subfolders included) by SHA-256, or in a
#   folder the user chooses. 'Patch' builds every complete model into the folder 'Plugins' next
#   to the patcher (Plugins/CLAP, Plugins/VST2). The templates decide the kind of plug-in (issue #112): Windows
#   templates give CLAP + VST2 for Windows x64, the Linux patcher carries Linux templates and gives CLAP only.
# * patcher --build [folder]: same without a window (prints like p256_builder.py).
# * patcher --selftest: checks the bundled templates (used by the release workflow); --selftest-out <file>
#   also writes the result to a file (a windowed exe prints nothing, used by the self-update's own test).
# * Language: the system language, else English; a menu at the top right switches it.
# * Update (issue #89): a release patcher looks for a newer release a moment after it has started and offers
#   it with the Update button (selfupdate.py); --no-update-check (or NUKED_P256_NO_UPDATE_CHECK=1) leaves out
#   the check at the start. Test options: --update-dir <folder with release files>, --update-test-version r<N>;
#   --after-update <old> is used by the update itself.
import sys, os, threading, queue, subprocess, locale, webbrowser
from pathlib import Path

FROZEN = getattr(sys, 'frozen', False)
HERE = Path(sys.executable).resolve().parent if FROZEN else Path(__file__).resolve().parent
if FROZEN and sys.platform == 'darwin' and HERE.parent.name == 'Contents':
    HERE = HERE.parents[2]                      # Patcher.app/Contents/MacOS -> folder holding the .app
CODE = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
sys.path.insert(0, str(CODE))
import p256_builder as builder                  # noqa: E402
try:
    from patcher_version import VERSION
except ImportError:
    VERSION = 'dev'

TEMPLATES = CODE / 'templates'


def template_kind() -> str:
    """'windows', 'linux', 'macos-arm64' or 'macos-x64' (p256_builder.plugin_kind of the bundled templates); selects
    the '_linux' and '_macos' texts."""
    try:
        with next(TEMPLATES.glob('*.p256tpl')).open('rb') as f:
            return builder.plugin_kind(f.read(8))
    except (StopIteration, OSError):
        return 'windows'


KIND = template_kind()
SYSTEM_NAME = {'macos-arm64': 'macOS Apple Silicon', 'macos-x64': 'macOS Intel'}   # {system} in the '_macos' texts
ICONS = CODE / 'icons'
ICON_FILES = ('patcher_16.png', 'patcher_32.png', 'patcher.png')   # window icon (Tk picks the best size)
PLUGINS = HERE / 'Plugins'
CHANGELOG_URL = 'https://github.com/NightFright2k19/Nuked-SC55-P256/blob/main/docs/changelog.md'
NAME = 'Nuked SC-55 P256 Patcher'


def system_language(known) -> str:
    names = []
    if sys.platform == 'win32':
        try:
            import ctypes
            names.append(locale.windows_locale.get(ctypes.windll.kernel32.GetUserDefaultUILanguage(), ''))
        except Exception:
            pass
    elif sys.platform == 'darwin':
        try:
            out = subprocess.run(['defaults', 'read', '-g', 'AppleLanguages'], capture_output=True,
                                 text=True, timeout=3).stdout
            names += [x.strip(' "(),\n') for x in out.split('\n') if x.strip(' "(),\n')]
        except Exception:
            pass
    for var in ('LC_ALL', 'LC_MESSAGES', 'LANG', 'LANGUAGE'):
        if os.environ.get(var):
            names.append(os.environ[var])
    try:
        names.append(locale.getlocale()[0] or '')
    except Exception:
        pass
    alias = {'iw': 'he', 'in': 'id', 'ji': 'yi'}          # old ISO codes still used by some systems
    for n in names:
        code = n.replace('-', '_').split('_')[0].split('.')[0].lower()
        code = alias.get(code, code)
        if code in known:
            return code
    return 'en'


def scan(folder: Path, notes=None):
    """Model list (p256_builder.plan) for the ROM files below folder; notes (list) receives the hints
    of p256_builder.note_lines."""
    skip = [PLUGINS]
    if not FROZEN:                              # running from the repository: skip its own files
        skip += [CODE / 'templates', CODE / 'src', CODE / '.git']
    found_notes = []
    found = builder.scan_roms(folder, skip, found_notes)
    items = builder.plan(found)
    multi = builder.plan_multi(found, TEMPLATES)    # the multi plug-in (issue #142): only when its template is bundled
    if multi:
        items.append(multi)
    if notes is not None:
        notes += builder.note_lines(items, found_notes)
    return items


def build(items, log, ini=False):
    """Builds the complete models; log(text); ini: also write the settings file <plug-in name>.ini next to each plug-in
    (issues #142 and #155; never over an existing file). Returns the titles that failed."""
    failed = []
    for item in items:
        try:
            paths = builder.build_model(item, TEMPLATES, PLUGINS)
        except Exception as e:                  # also unexpected errors: the patcher must not freeze
            log(f"[!!] {item['title']}: {e if isinstance(e, (ValueError, OSError)) else f'{type(e).__name__}: {e}'}\n")
            failed.append(item['title'])
            continue
        note = ' (CTF patch applied)' if item['ctf'] else ''
        log(f"[ok] {item['title']}{note}: {', '.join(p.relative_to(PLUGINS.parent).as_posix() for p in paths)}\n")
        for _, role in item['parts']:
            log(f"       {role:8} <- {item['have'][role]}\n")
        if ini:
            name = f"{item['file']}.ini"
            try:
                made = builder.write_ini(item, paths)
            except OSError as e:
                log(f"[!!] {name}: {e}\n")
                failed.append(item['title'])
                continue
            log(f"[ok] {name}: {', '.join(p.relative_to(PLUGINS.parent).as_posix() for p in made) or 'exists, kept'}\n")
    return failed


def run_build(folder: Path, ini=False) -> int:
    print(f'{NAME} {VERSION}\n')
    builder.lenient_output()
    notes = []
    items = scan(folder, notes)
    for line in notes:
        print(line)
    for it in items:
        if it['missing'] and any(it['have'].values()):
            print(f"[--] {it['title']}: incomplete, missing: {', '.join(it['missing'])}")
        elif it['missing']:
            print(f"[--] {it['title']}: no ROMs found")
    done = [it for it in items if not it['missing']]
    failed = build(done, lambda t: print(t, end=''), ini)
    n = len(done) - len(failed)
    print(f'\n{n} plugin(s) created in {PLUGINS}.' if n else '\nNo plugin created.')
    return 0 if n and not failed else 2


def selftest(out: Path | None = None) -> int:
    for _, name, title, parts in builder.MODELS:
        tpl = TEMPLATES / f'{name}.p256tpl'
        assert tpl.is_file(), f'template missing: {tpl}'
        data = builder.fill_template(tpl.read_bytes(), [(loc, b'\0' * 64) for loc, _ in parts], title)
        assert data.count(builder.MAGIC) == 1, f'template broken: {tpl}'
        assert builder.verify_plugin(data) == KIND, f'template of another system: {tpl}'   # Windows PE, Linux ELF, Mach-O
        if KIND.startswith('macos'):
            assert builder.verify_plugin(builder.macho_resign(data)) == KIND, f'signature not renewed: {tpl}'
    multi = TEMPLATES / f'{builder.MULTI_TEMPLATE}.p256tpl'
    if multi.is_file():                             # optional: only the development builds of the multi plug-in (issue #142)
        data = builder.fill_template(multi.read_bytes(), [(0, b'\0' * 64)], builder.MULTI_TITLE)
        assert data.count(builder.MAGIC) == 1, f'template broken: {multi}'
        assert builder.verify_plugin(data) == KIND, f'template of another system: {multi}'
        if KIND.startswith('macos'):
            assert builder.verify_plugin(builder.macho_resign(data)) == KIND, f'signature not renewed: {multi}'
    assert len(builder.apply_ctf(bytes(524288))) == 524288
    for f in ICON_FILES:
        assert (ICONS / f).is_file(), f'icon missing: {ICONS / f}'
    import selfupdate
    assert selfupdate.asset_name(1).startswith('Nuked-SC55-P256-Patcher-r1-'), 'selfupdate'
    print('selftest ok', VERSION)
    if out is not None:                             # a windowed exe prints nothing; the self-update reads this
        out.write_text(f'selftest ok {VERSION}\n')
    return 0


RTL = {'ar', 'fa', 'he'}


def shape_rtl(text: str, width: int = 0) -> str:
    """Tk on Linux (Xft) neither joins Arabic letters nor reorders right-to-left text; Windows and
    macOS do both themselves. On Linux the text is prepared with arabic_reshaper and python-bidi
    (bundled in the release build); without them it is shown unchanged. Long texts are wrapped
    here (width = characters per line) before reordering, since Tk would wrap the reordered text
    from the wrong end."""
    if sys.platform in ('win32', 'darwin'):
        return text
    try:
        import arabic_reshaper
        from bidi.algorithm import get_display
    except ImportError:
        return text
    import textwrap
    lines = textwrap.wrap(text, width) if width else [text]
    return '\n'.join(get_display(arabic_reshaper.reshape(line)) for line in lines)


def main_window():
    import tkinter as tk
    from tkinter import ttk, filedialog, messagebox
    from patcher_i18n import TEXT, LANGUAGES
    import selfupdate

    root = tk.Tk()
    root.title(f'{NAME} {VERSION}')
    root.resizable(False, False)
    try:
        root._icons = [tk.PhotoImage(file=str(ICONS / f)) for f in ICON_FILES]   # keep references
        root.iconphoto(True, *root._icons)
    except Exception:                       # a missing or unreadable icon must never stop the patcher
        pass
    st = dict(lang=system_language(LANGUAGES), folder=HERE, items=[], busy=False, details=False,
              status=('scanning', {}), asked=False)
    q = queue.Queue()

    def T(key, width=0, **kw):
        if KIND.startswith('macos') and key + '_macos' in TEXT['en']:
            key += '_macos'
        elif KIND != 'windows' and key + '_linux' in TEXT['en']:
            key += '_linux'
        text = TEXT[st['lang']].get(key, TEXT['en'][key]).format(system=SYSTEM_NAME.get(KIND, ''), **kw)
        return shape_rtl(text, width) if st['lang'] in RTL else text

    shown = {code: shape_rtl(name) if code in RTL else name for code, name in LANGUAGES.items()}

    frame = ttk.Frame(root, padding=14)
    frame.grid(sticky='nsew')
    head = ttk.Frame(frame)
    head.grid(row=0, column=0, columnspan=4, sticky='ew')
    ttk.Label(head, text=NAME, font=('TkDefaultFont', 13, 'bold')).pack(side='left')
    lang_var = tk.StringVar(value=shown[st['lang']])
    lang_box = ttk.Combobox(head, textvariable=lang_var, values=list(shown.values()),
                            state='readonly', width=16, height=len(LANGUAGES))
    lang_box.pack(side='right')
    intro = ttk.Label(frame, wraplength=520)
    intro.grid(row=1, column=0, columnspan=4, sticky='w', pady=(2, 10))
    box = ttk.LabelFrame(frame, padding=10)
    box.grid(row=2, column=0, columnspan=4, sticky='ew')
    box.columnconfigure(1, weight=1)
    folder_lbl = ttk.Label(box)
    folder_lbl.grid(row=0, column=0, sticky='w')
    folder_val = ttk.Label(box, foreground='#444')
    folder_val.grid(row=0, column=1, sticky='w', padx=6)
    browse = ttk.Button(box)
    browse.grid(row=0, column=2, sticky='e')
    rows = ttk.Frame(box)
    rows.grid(row=1, column=0, columnspan=3, sticky='ew', pady=(8, 0))
    rows.columnconfigure(1, weight=1)
    ini_var = tk.BooleanVar(value=False)            # also write <plug-in name>.ini next to each plug-in (issues #142, #155)
    ini_chk = ttk.Checkbutton(box, variable=ini_var)
    target = ttk.Label(frame, foreground='#444')
    target.grid(row=3, column=0, columnspan=4, sticky='w', pady=(8, 0))
    progress = ttk.Progressbar(frame, mode='determinate')
    progress.grid(row=4, column=0, columnspan=4, sticky='ew', pady=(8, 0))
    ttk.Separator(frame).grid(row=5, column=0, columnspan=4, sticky='ew', pady=10)
    status_box = ttk.Frame(frame)
    status_box.grid(row=6, column=0, sticky='w')
    status = ttk.Label(status_box, wraplength=330)
    status.pack(anchor='w')
    whats_new = ttk.Label(status_box, foreground='#0b57d0', cursor='hand2',
                          font=('TkDefaultFont', 9, 'underline'))
    whats_new.pack(anchor='w', pady=(6, 0))
    whats_new.bind('<Button-1>', lambda e: webbrowser.open(CHANGELOG_URL))
    det_btn = ttk.Button(frame)
    det_btn.grid(row=6, column=2, sticky='e', padx=6)
    patch_btn = ttk.Button(frame, width=14)
    patch_btn.grid(row=6, column=3, sticky='e')
    open_btn = ttk.Button(frame)
    cur = selfupdate.current(VERSION)
    upd_on = selfupdate.enabled(VERSION, FROZEN)
    # state: None, checking, new, current, error, load, verify, start, failed; quiet: no message (the check at the start)
    upd = dict(state=None, rev=None, err='', done=0, total=0, quiet=True)
    upd_btn = ttk.Button(frame)
    upd_note = ttk.Label(frame, wraplength=330)
    if upd_on:
        upd_btn.grid(row=6, column=1, sticky='e')
    log = tk.Text(frame, height=14, width=80, font=('TkFixedFont', 9), state='disabled')
    frame.columnconfigure(0, weight=1)

    def ready_items():
        return [it for it in st['items'] if not it['missing']]

    def refresh():
        intro['text'] = T('intro', 70)
        whats_new['text'] = T('whats_new')
        box['text'] = T('files')
        folder_lbl['text'] = T('folder') + ':'
        folder_val['text'] = str(st['folder'])
        browse['text'] = T('browse')
        for w in rows.winfo_children():
            w.destroy()
        row = 0
        for it in st['items']:
            i = row
            row += 1
            if not it['missing']:
                mark, color, text = '✔', '#1a7f37', T('complete_ctf') if it['ctf'] else T('complete')
            elif any(it['have'].values()):
                mark, color, text = '✘', '#c62828', T('missing', roles=', '.join(it['missing']))
            else:
                mark, color, text = '–', '#888', T('none')
            ttk.Label(rows, text=mark, foreground=color, width=2).grid(row=i, column=0, sticky='w')
            ttk.Label(rows, text=it['title']).grid(row=i, column=1, sticky='w', padx=6)
            ttk.Label(rows, text=text, foreground='#555').grid(row=i, column=2, sticky='e')
            if it.get('models'):                # the multi plug-in: which models it will contain
                ttk.Label(rows, text='  ·  '.join(it['models']), foreground='#777',
                          font=('TkDefaultFont', 8)).grid(row=row, column=1, columnspan=2, sticky='w', padx=6)
                row += 1
        ini_chk['text'] = T('ini_option', 60)
        if ready_items():
            ini_chk.grid(row=2, column=0, columnspan=3, sticky='w', pady=(8, 0))
        else:
            ini_chk.grid_remove()
        ini_chk.state(['disabled'] if st['busy'] else ['!disabled'])
        target['text'] = T('target') + ':  ' + str(PLUGINS)
        key, kw = st['status']
        status['text'] = T(key, 40, **kw)
        det_btn['text'] = T('hide') if st['details'] else T('details')
        patch_btn['text'] = T('patch')
        open_btn['text'] = T('open_folder')
        patch_btn.state(['!disabled'] if not st['busy'] and ready_items() else ['disabled'])
        browse.state(['disabled'] if st['busy'] else ['!disabled'])
        refresh_upd()

    def refresh_upd():
        if not upd_on:
            return
        s, v = upd['state'], f"r{upd['rev']}"
        av = f'Autobuild {v}'                                         # the name of the release, in the messages of the update itself
        upd_btn['text'] = T('upd_btn')
        upd_btn.state(['disabled'] if st['busy'] or s in ('checking', 'load', 'verify', 'start') else ['!disabled'])
        mb = lambda n: f'{n / 1e6:.1f}'   # noqa: E731
        note, color = {
            'checking': ('' if upd['quiet'] else T('upd_checking'), '#444'),
            'new': (T('upd_new', ver=v), '#1a7f37'),
            'current': ('' if upd['quiet'] else T('upd_none', ver=f'r{cur}'), '#444'),
            'error': ('' if upd['quiet'] else T('upd_fail', err=upd['err']), '#b3261e'),
            'load': (T('upd_load', ver=av, done=mb(upd['done']), total=mb(upd['total']) if upd['total'] else '?'), '#444'),
            'verify': (T('upd_verify', ver=av), '#444'),
            'start': (T('upd_start', ver=av), '#444'),
            'failed': (T('upd_fail', err=upd['err']), '#b3261e'),
        }.get(s, ('', '#444'))
        upd_note.configure(text=note, foreground=color)
        if note:
            upd_note.grid(row=7, column=0, columnspan=3, sticky='w', pady=(8, 0))
        else:
            upd_note.grid_remove()

    def start_check(manual):
        if upd['state'] in ('checking', 'load', 'verify', 'start'):
            return
        upd.update(state='checking', quiet=not manual)
        refresh_upd()

        def work():
            try:
                q.put(('upd_checked', selfupdate.latest_revision(), '', manual))
            except Exception as e:
                q.put(('upd_checked', None, str(e) or type(e).__name__, manual))
        threading.Thread(target=work, daemon=True).start()

    def upd_checked(rev, err, manual):
        if err:
            upd.update(state='error', err=err, quiet=not manual)
        elif rev is not None and cur is not None and rev > cur:
            upd.update(state='new', rev=rev, quiet=False)
        else:
            upd.update(state='current', quiet=not manual)
        refresh_upd()
        if manual and upd['state'] == 'new':
            upd_click()

    def upd_click():
        if upd['state'] == 'new':
            if messagebox.askokcancel(T('upd_btn'), T('upd_ask', ver=f"Autobuild r{upd['rev']}")):
                start_update()
        else:
            start_check(True)

    def start_update():
        st['busy'] = True
        upd.update(state='load', done=0, total=0, err='')
        progress.configure(mode='determinate', maximum=100, value=0)
        refresh()
        rev = upd['rev']

        def work():
            try:
                cmd = selfupdate.perform(rev, HERE, FROZEN, lambda d, t: q.put(('upd_prog', d, t)),
                                         lambda key: q.put(('upd_stage', key)))
            except Exception as e:
                q.put(('upd_failed', str(e) or type(e).__name__))
                return
            q.put(('upd_ready', cmd))
        threading.Thread(target=work, daemon=True).start()

    def upd_prog(done, total):
        upd.update(state='load', done=done, total=total)
        progress.configure(value=100 * done / total if total else 0)
        refresh_upd()

    def upd_stage(key):
        upd['state'] = key
        progress.configure(value=100)
        refresh_upd()

    def upd_ready(cmd):
        upd['state'] = 'start'
        refresh_upd()
        try:
            selfupdate.launch(cmd, HERE)
        except Exception as e:
            return upd_failed(str(e) or type(e).__name__)
        root.after(400, root.destroy)

    def upd_failed(err):
        st['busy'] = False
        upd.update(state='failed', err=err)
        progress.configure(value=0)
        refresh()

    def set_status(key, **kw):
        st['status'] = (key, kw)
        refresh()

    def write_log(text):
        log.configure(state='normal')
        log.insert('end', text)
        log.see('end')
        log.configure(state='disabled')

    def start_scan():
        st['busy'] = True
        set_status('scanning')
        progress.configure(mode='indeterminate')
        progress.start(12)

        def work():
            try:
                notes = []
                items = scan(st['folder'], notes)
                for line in notes:
                    q.put(('line', line + '\n'))
                q.put(('scanned', items))
            except Exception as e:
                q.put(('line', f'{e}\n'))
                q.put(('scanned', []))
        threading.Thread(target=work, daemon=True).start()

    def scanned(items):
        progress.stop()
        progress.configure(mode='determinate', value=0)
        st.update(busy=False, items=items)
        n = len(ready_items())
        if n:
            set_status('ready', n=n)
        else:
            set_status('need_roms' if st['folder'] == HERE else 'no_roms')
        if not n and st['folder'] == HERE and not st['asked']:
            st['asked'] = True
            root.after(200, choose_folder)

    def choose_folder():
        d = filedialog.askdirectory(title=T('pick_folder'), initialdir=str(st['folder']))
        if d:
            st['folder'] = Path(d)
            start_scan()

    def toggle_details():
        st['details'] = not st['details']
        if st['details']:
            log.grid(row=8, column=0, columnspan=4, sticky='nsew', pady=(10, 0))
        else:
            log.grid_remove()
        refresh()

    def start_patch():
        items = ready_items()
        want_ini = ini_var.get()
        st['busy'] = True
        open_btn.grid_remove()
        progress.configure(maximum=len(items), value=0)

        def work():
            failed = []
            try:
                for i, it in enumerate(items):
                    q.put(('step', i, len(items), it['title']))
                    failed += build([it], lambda t: q.put(('line', t)), want_ini)
            except Exception as e:              # never leave the window in the "patching" state
                q.put(('line', f'[!!] {type(e).__name__}: {e}\n'))
                failed += [it['title'] for it in items if it['title'] not in failed][:1] or ['?']
            finally:
                q.put(('finished', len(items) - len(failed), failed))
        threading.Thread(target=work, daemon=True).start()

    def step(i, total, title):
        progress.configure(value=i)
        set_status('patching', model=title, i=i + 1, total=total)

    def finished(n, failed):
        st['busy'] = False
        progress.configure(value=progress['maximum'])
        if failed:
            set_status('failed', models=', '.join(failed))
            if not st['details']:
                toggle_details()
        else:
            set_status('done', n=n)
        open_btn.grid(row=7, column=3, sticky='e', pady=(8, 0))

    def open_folder():
        p = str(PLUGINS)
        if sys.platform == 'win32':
            os.startfile(p)
        elif sys.platform == 'darwin':
            subprocess.Popen(['open', p])
        else:
            subprocess.Popen(['xdg-open', p])

    def pick_lang(_=None):
        st['lang'] = {v: k for k, v in shown.items()}[lang_var.get()]
        refresh()

    def poll():
        try:
            while True:
                m = q.get_nowait()
                {'scanned': scanned, 'line': write_log, 'step': step, 'finished': finished,
                 'upd_checked': upd_checked, 'upd_prog': upd_prog, 'upd_stage': upd_stage,
                 'upd_ready': upd_ready, 'upd_failed': upd_failed}[m[0]](*m[1:])
        except queue.Empty:
            pass
        root.after(80, poll)

    browse['command'] = choose_folder
    det_btn['command'] = toggle_details
    patch_btn['command'] = start_patch
    open_btn['command'] = open_folder
    upd_btn['command'] = upd_click
    lang_box.bind('<<ComboboxSelected>>', pick_lang)
    refresh()
    start_scan()
    poll()
    old = os.environ.get('NUKED_P256_AFTER_UPDATE', '')
    if old:
        threading.Thread(target=selfupdate.after_update, args=(old, FROZEN), daemon=True).start()   # just updated
    if upd_on and selfupdate.auto_check():
        root.after(1500, lambda: start_check(False))
    root.mainloop()


def option(name: str) -> str | None:
    a = sys.argv
    return a[a.index(name) + 1] if name in a and a.index(name) + 1 < len(a) else None


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--selftest':
        out = option('--selftest-out')
        sys.exit(selftest(Path(out) if out else None))
    elif len(sys.argv) > 1 and sys.argv[1] == '--build':
        args = [a for a in sys.argv[2:] if a != '--ini']     # --ini: also write the .ini file of each plug-in
        sys.exit(run_build(Path(args[0]).resolve() if args else HERE, '--ini' in sys.argv))
    else:
        for opt, env in (('--update-dir', 'NUKED_P256_UPDATE_DIR'), ('--update-test-version', 'NUKED_P256_UPDATE_TEST_VERSION'),
                         ('--after-update', 'NUKED_P256_AFTER_UPDATE')):
            if option(opt) is not None:
                os.environ[env] = option(opt)
        if '--no-update-check' in sys.argv:
            os.environ['NUKED_P256_NO_UPDATE_CHECK'] = '1'
        main_window()
