#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-2.0-only
"""Daisy R9 • select a system profile. Samples only live in the user's RAM."""
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess as sp
import sys
import threading
import time
from array import array

MIC = 'alsa_input.platform-c051000.sound-card.HiFi__Mic1__source'
PROFILES = ('stock', 'top', 'eans')
UCM = Path('/usr/share/alsa/ucm2/Xiaomi/daisy/HiFi.conf')
STOCK = '59510ded490dd78860761216a6db6a7f0d225af042c6d10132bdcb156eb1bcf8'
UPPER = 'c8db7964ff923fc86d9eaa76089d42fa75297b81172c6422cfdbbde6aeec93e7'
Q = Path('/sys/module/q6adm/parameters')
SYS = Path('/usr/libexec/daisy-microphone')
ICON = '/usr/share/icons/hicolor/scalable/apps/org.daisy.Microphone.svg'
PENDING = Path('/run/daisy-microphone-started-as')
RU = any(os.getenv(k, '').lower().startswith('ru') for k in ('LANGUAGE', 'LC_ALL', 'LC_MESSAGES', 'LANG'))

def tr(en, ru):
    return ru if RU else en

NAMES = {'stock':tr('Lower mic', 'Нижний'), 'top':tr('Upper mic', 'Верхний'),
         'eans':tr('Upper mic + EANS', 'Верхний + EANS'),
         'unknown':tr('Unavailable', 'Недоступно')}
DETAIL = {'stock':tr('Default · next to USB', 'Штатный · рядом с USB'),
          'top':tr('No added noise reduction', 'Без шумоподавления'),
          'eans':tr('Noise reduction on the audio DSP', 'Шумоподавление на DSP')}

# Shown in the application without a network connection or extra dependencies.
GUIDE = (
    (tr('For speech, try Upper mic + EANS.', 'Для речи попробуйте «Верхний + EANS».'),
     tr('It reduces steady noise like a fan. Start recording, wait one second, then speak.',
        'Он уменьшает постоянный фоновый шум, например гул вентилятора. После начала записи подождите секунду и говорите.')),
    (tr('Hear the difference', 'Как услышать разницу'),
     tr('Close the camera. Choose a profile, save it and restart your phone. Open the app and record a new sample. Existing recordings stay the same.',
        'Закройте камеру. Выберите профиль, сохраните его и перезагрузите телефон. Откройте приложение и запишите новую пробу. Прежняя запись не изменится.')),
    (tr('Other options', 'Другие варианты'),
     tr('Use the lower mic near USB for close speech. Use the upper mic without EANS to keep room sounds. Daisy Camera shares this setting when it records from Mic1.',
        'Нижний микрофон рядом с USB подходит для речи вблизи. Верхний без EANS лучше сохраняет звуки комнаты. Выбор действует также в Daisy Camera при записи со встроенного входа Mic1.')),
)

def profile_action(active, saved, selected):
    """Never offer a test until all three known profiles agree."""
    if selected not in PROFILES or (saved not in PROFILES and selected != 'stock'):
        return 'unknown'
    if selected != saved:
        return 'save'
    if active not in PROFILES:
        return 'unknown'
    return 'ready' if active == saved else 'restart'


def notice(active, saved, selected, restored=False):
    now = tr('Now · ', 'Сейчас · ') + NAMES[active]
    after = tr('After restart · ', 'После перезагрузки · ') + NAMES[saved]
    if saved not in PROFILES:
        return (tr('Saved profile unknown.', 'Сохранённый профиль неизвестен.'),
                tr('Restore the lower mic to recover.', 'Попробуйте восстановить нижний микрофон.'))
    if active not in PROFILES:
        return (tr('Active profile unknown.', 'Не удалось определить текущий профиль.'),
                tr('Saved · ', 'Сохранён · ') + NAMES[saved] +
                tr('\nRestart from the power menu and check again.', '\nПерезагрузите телефон через меню питания и проверьте ещё раз.'))
    if selected != saved:
        if selected == active:
            return (tr('Save to keep the current mic.', 'Сохраните, чтобы оставить текущий микрофон.'),
                    now + '\n' + tr('Otherwise the next boot will use ', 'Иначе после перезагрузки будет выбран ') + NAMES[saved])
        title = tr('The current profile is still active.', 'Пока звучит прежний микрофон.')
        help_text = tr('Save your choice and restart the phone.', 'Сохраните выбор и перезагрузите телефон.')
        saved_line = tr('Saved · ', 'Сохранён · ') + NAMES[saved]
        return title, help_text + '\n' + now + ('\n' + saved_line if saved != active else '')
    if saved != active:
        return (tr('Restart your phone to hear the change.', 'Нужна перезагрузка телефона.'),
                tr('Until then, recordings use the previous settings.', 'До неё вы будете слышать прежний звук.') +
                '\n' + now + '\n' + after)
    if restored:
        return tr('Current profile kept. No restart needed.', 'Текущий профиль сохранён. Перезагрузка не нужна.'), now
    return now, tr('For Camera and apps using Mic1.', 'Для камеры и приложений с входом Mic1.')


def read(path):
    try:
        return path.read_text().strip()
    except (ValueError, OSError):
        return ''

def boot_profile(saved, marker=PENDING):
    # Only an absent boot marker means the saved route is already active.
    try:
        initial = marker.read_text().strip()
    except FileNotFoundError:
        return saved
    except (OSError, ValueError):
        return 'unknown'
    return initial if initial in PROFILES else 'unknown'


def sysinfo():
    try:
        ucm = hashlib.sha256(UCM.read_bytes()).hexdigest()
    except OSError:
        ucm = ''
    overrides = Path('/usr/lib/modules') / os.uname().release / 'updates/daisy-mic-r8'
    count = sum((overrides / n).is_file() for n in ('q6adm.ko', 'snd-soc-apq8016-sbc.ko'))
    saved = 'unknown'
    if ucm == STOCK and count == 0:
        saved = 'stock'
    if ucm == UPPER and count in (0,2):
        saved = 'eans' if count == 2 else 'top'
    have = boot_profile(saved)
    verified = read(Q/'daisy_verified')
    if have == 'eans' and (read(Q/'daisy_calibrated') != 'Y' or read(Q/'daisy_failures') != '0'):
        have = 'unknown'
    elif have != 'eans' and (Q/'daisy_calibrated').exists():
        have = 'unknown'
    return have,saved,have=='eans' and verified.isdecimal() and int(verified)>0


def applied_count():
    value = read(Q/'daisy_applied')
    return int(value) if value.isdecimal() else None


def dsp_message(before, after, verified):
    # The driver normally reads back tuning only once per boot. A new setup
    # increments daisy_applied even if the tuning was already verified.
    if verified and before is not None and after is not None and after > before:
        return tr('EANS setup detected during recording.', 'При записи DSP применил настройки EANS.')
    if verified:
        return tr('DSP verified EANS this boot. No new setup confirmed.',
                  'DSP подтвердил EANS после загрузки. Новое включение не подтверждено.')
    return tr('DSP did not confirm EANS.', 'Подтверждения EANS от DSP нет.')

def pulse(args):
    q=sp.run(['/usr/bin/pactl',*args],stdin=sp.DEVNULL,capture_output=True,timeout=5,env=dict(os.environ,LC_ALL='C'))
    if q.returncode: raise RuntimeError('pulse')
    return q.stdout
def idle():
    if pulse(['list','short','source-outputs']).strip() or pulse(['list','short','sink-inputs']).strip():
        raise RuntimeError('busy')
def getmic():
    if MIC.encode() not in [r.split()[1] for r in pulse(['list','short','sources']).splitlines() if len(r.split())>=2]:
        raise RuntimeError('source')
def preview(samples):
    # Listening only. Do not adjust the sound card or replace the captured samples.
    pcm=array('h',samples)
    if sys.byteorder!='little': pcm.byteswap()
    peak=max(abs(x) for x in pcm)
    if peak < 2: raise RuntimeError('quiet')
    gain=min(100.0, 18600.0 / peak)
    out=array('h',(int(x*gain) for x in pcm))
    if sys.byteorder!='little': out.byteswap()
    return out.tobytes(),20*math.log10(peak/32768),20*math.log10(gain)

def graphical():
    import gi
    gi.require_version('Gtk','3.0')
    from gi.repository import Gtk,Gio,GLib,Gdk,Pango
    GLib.set_prgname('org.daisy.Microphone')
    lang=tr('Daisy Microphone','Микрофон Daisy')
    GLib.set_application_name(lang)
    css=b"""
    #microphone {background:#0a202c;color:#f3fbfc;}
    #microphone label {color:#f0fafc;font-size:15px;}
    #microphone .title {font-weight:800;font-size:20px;}
    #microphone .heading {font-weight:700;font-size:16px;}
    #microphone .tag {font-weight:700;color:#7ee6d1;font-size:13px;letter-spacing:0.7px;}
    #microphone .hint {font-size:14px;color:#bad0d9;}
    #microphone .warning {font-size:14px;color:#ffda89;}
    #microphone .notice {background:#123d46;border-radius:14px;padding:10px 12px;}
    #microphone .notice label {color:#ecfffa;font-size:16px;}
    #microphone .notice.attention {background:#ffdf94;}
    #microphone .notice.attention label {color:#25200f;}
    #microphone .notice .headline {font-size:18px;font-weight:800;}
    #microphone .small {font-size:13px;color:#acd0d5;}
    #microphone .explain {font-size:16px;color:#d7eaf1;}
    #microphone .section {font-weight:700;font-size:17px;color:#7ee6d1;}
    #microphone button.guide {background:#12303e;border:1px solid #295261;}
    #microphone button.guide:active {background:#205164;}
    #microphone button.guide label {color:#90f3df;font-size:15px;}
    #microphone button {border-radius:15px;background:#18394a;box-shadow:none;text-shadow:none;
                        margin:0;min-height:38px;padding:4px 10px;border:1px solid transparent;}
    #microphone button label {font-weight:700;}
    #microphone button .hint {font-weight:400;}
    #microphone button:active {background:#305669;}
    #microphone button.choice {padding:7px 12px;min-height:42px;background:#12303e;}
    #microphone button.choice.chosen {border:2px solid #65e2ca;padding:6px 11px;background:#124043;}
    #microphone .radio {font-size:22px;color:#92b2c5;}
    #microphone .chosen .radio {color:#72f5d4;}
    #microphone button.apply {background:#68ebd3;border-radius:14px;}
    #microphone button.apply label {color:#071f26;font-size:16px;}
    #microphone button:disabled {background:#1c3845;}
    #microphone button:disabled label {color:#84a2ad;}
    #microphone button.exit {padding:0;min-width:38px;min-height:38px;}
    #microphone button.exit label {font-size:22px;}
    #microphone progressbar trough {min-height:5px;background:#264b55;border:none;}
    #microphone progressbar progress {min-height:5px;background:#67e6ce;border:none;}
    """
    def label(s,style='hint',wrap=False):
        l=Gtk.Label(label=s,xalign=0)
        l.get_style_context().add_class(style)
        if wrap:
            l.set_line_wrap(True)
            l.set_line_wrap_mode(Pango.WrapMode.WORD_CHAR)
            l.set_max_width_chars(25)
            l.set_hexpand(True)
        return l
    def add(box,child,expand=False):
        box.pack_start(child,expand,expand,0)
        return child
    def button(s,f,style=''):
        b=Gtk.Button(label=s)
        if style:b.get_style_context().add_class(style)
        b.connect('clicked',f)
        return b
    def col(gap=5):return Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=gap)
    def row(gap=8):return Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL,spacing=gap)

    class Window:
        def __init__(self, app):
            self.win=Gtk.ApplicationWindow(application=app,title=lang)
            self.win.set_default_size(360,680)
            self.win.set_name('microphone')
            self.win.set_icon_from_file(ICON)
            self.win.set_decorated(False)
            self.win.connect('delete-event',self.on_close)
            theme=Gtk.CssProvider()
            theme.load_from_data(css)
            Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(),theme,Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
            main=col(8)
            main.set_border_width(15)
            self.pages=Gtk.Stack()
            self.pages.set_transition_type(Gtk.StackTransitionType.SLIDE_LEFT_RIGHT)
            self.pages.set_transition_duration(150)
            self.win.add(self.pages)
            self.pages.add_named(main,'profiles')
            self.win.connect('key-press-event',self.on_key)
            h=add(main,row())
            ico=Gtk.Image.new_from_file(ICON)
            ico.set_from_pixbuf(self.win.get_icon().scale_simple(39,39,2))
            add(h,ico)
            add(h,label(lang,'title'),True)
            self.exit=add(h,button('×',self.close,'exit'))
            scroll=add(main,Gtk.ScrolledWindow(),True)
            scroll.set_policy(Gtk.PolicyType.NEVER,Gtk.PolicyType.AUTOMATIC)
            scroll.set_shadow_type(Gtk.ShadowType.NONE)
            body=col(8)
            body.set_margin_top(5)
            body.set_margin_bottom(4)
            scroll.add(body)
            title=add(body,label(tr('SYSTEM PROFILE','ПРОФИЛЬ СИСТЕМЫ'),'tag'))
            title.set_margin_top(5)
            self.profiles={}
            for key in PROFILES:
                b=add(body,Gtk.Button())
                b.get_style_context().add_class('choice')
                line=row(10)
                b.add(line)
                c=add(line,col(2),True)
                add(c,label(NAMES[key],'heading'))
                add(c,label(DETAIL[key],'hint',True))
                mark=add(line,label('○','radio'))
                b.connect('clicked',self.choose,key)
                self.profiles[key]=(b,mark)
            sec=add(body,label(tr('LISTEN TO CURRENT MIC','ПРОБА ТЕКУЩЕГО ВХОДА'),'tag'))
            sec.set_margin_top(7)
            pair=add(body,row())
            pair.set_homogeneous(True)
            self.record=add(pair,button(tr('Record · 6 s','Запись · 6 с'),self.record_now),True)
            self.listen=add(pair,button(tr('Play','Слушать'),self.play),True)
            self.bar=add(body,Gtk.ProgressBar())
            self.note=add(body,label(tr('Temporary sample. Closing this window erases it.',
                                      'Проба хранится в памяти до закрытия окна.'),'small',True))
            self.dsp=add(body,label('','tag',True))
            self.guide=add(body,button(tr('How the profiles work  ›','Как работают профили  ›'),self.explain,'guide'))
            self.guide.set_margin_top(10)
            self.msg=add(main,label('','warning',True))
            # Always visible outside the scroller, independent of transient errors.
            self.banner=add(main,col(4))
            self.banner.get_style_context().add_class('notice')
            self.headline=add(self.banner,label('','headline',True))
            self.detail=add(self.banner,label('','detail',True))
            self.apply=add(main,button('',self.apply_now,'apply'))
            help_page=col(10)
            help_page.set_border_width(15)
            self.pages.add_named(help_page,'guide')
            head=add(help_page,row())
            self.back=add(head,button('‹',self.back_to_profiles,'exit'))
            self.back.get_accessible().set_name(tr('Back to profiles','К профилям'))
            add(head,label(tr('Microphone guide','О микрофонах'),'title'),True)
            self.help_scroll=add(help_page,Gtk.ScrolledWindow(),True)
            self.help_scroll.set_policy(Gtk.PolicyType.NEVER,Gtk.PolicyType.AUTOMATIC)
            self.help_scroll.set_shadow_type(Gtk.ShadowType.NONE)
            article=col(5)
            article.set_margin_end(6)
            article.set_margin_bottom(12)
            self.help_scroll.add(article)
            for i,(heading,para) in enumerate(GUIDE):
                add(article,label(heading,'section',True)).set_margin_top(12 if i else 4)
                add(article,label(para,'explain',True))
            add(help_page,button(tr('Back to profiles','К профилям'),self.back_to_profiles,'apply'))
            self.busy=''
            self.saved_sample=None
            self.restored=False
            self.dsp_result=''
            self.process=None
            self.cancelled=threading.Event()
            self.active,self.on_disk,self.verified=sysinfo()
            self.selected=self.on_disk if self.on_disk in PROFILES else 'stock'
            self.win.show_all()
            self.show()
        def explain(self,*_):
            if self.busy:return
            self.pages.set_visible_child_name('guide')
            self.help_scroll.get_vadjustment().set_value(0)
            self.back.grab_focus()
        def back_to_profiles(self,*_):
            self.pages.set_visible_child_name('profiles')
            self.guide.grab_focus()
            self.refresh()
        def on_key(self,win,event):
            if self.pages.get_visible_child_name()=='guide' and event.keyval in (Gdk.KEY_Escape,Gdk.KEY_Back):
                self.back_to_profiles()
                return True
            return False
        def refresh(self):
            """Don't act on a stale button if a different process changed Mic1."""
            active,saved,verified=sysinfo()
            if (active,saved)==(self.active,self.on_disk):
                self.verified=verified
                return True
            self.active,self.on_disk,self.verified=active,saved,verified
            self.selected=saved if saved in PROFILES else 'stock'
            self.restored=False
            self.clear_sample()
            self.show(tr('The profile changed. Check your choice.', 'Профиль изменился. Проверьте выбор.'))
            return False
        def clear_sample(self):
            self.saved_sample=None
            self.dsp_result=''
            self.note.set_text(tr('Temporary sample. Closing this window erases it.',
                                  'Проба хранится в памяти до закрытия окна.'))
            self.bar.set_fraction(0)
        def show(self,msg=None):
            a,b=self.active,self.on_disk
            action=profile_action(a,b,self.selected)
            title,detail=notice(a,b,self.selected,self.restored)
            self.headline.set_text(title)
            self.detail.set_text(detail)
            style=self.banner.get_style_context()
            (style.remove_class if action=='ready' else style.add_class)('attention')
            dsp=self.dsp_result
            if action=='ready' and a=='eans' and not dsp:
                dsp=(tr('DSP verified EANS this boot.', 'DSP подтвердил EANS после загрузки.')
                     if self.verified else tr('Record to check EANS.', 'Запишите пробу для проверки EANS.'))
            self.dsp.set_text(dsp)
            self.dsp.set_visible(bool(dsp) and action=='ready')
            for k,(btn,mark) in self.profiles.items():
                chosen=k==self.selected
                mark.set_text('●' if chosen else '○')
                style=btn.get_style_context()
                (style.add_class if chosen else style.remove_class)('chosen')
                btn.get_accessible().set_name(NAMES[k]+(tr(' selected',' выбран') if chosen else ''))
                btn.set_sensitive(not self.busy and (k=='stock' or b!='unknown'))
            ready=not self.busy and action=='ready'
            self.record.set_sensitive(ready)
            self.listen.set_sensitive(ready and bool(self.saved_sample))
            self.guide.set_sensitive(not self.busy)
            self.exit.set_sensitive(self.busy!='apply')
            self.apply.set_sensitive(not self.busy and action in ('save','restart'))
            if self.busy=='apply':text=tr('Saving…','Сохраняю…')
            elif self.busy=='reboot':text=tr('Restart requested…','Запрошена перезагрузка…')
            elif action=='save':text=tr('Save profile','Сохранить профиль')
            elif action=='restart':text=tr('Restart phone…','Перезагрузить телефон…')
            elif action=='unknown':text=tr('Profile unknown','Профиль неизвестен')
            else:text=tr('Profile active','Профиль активен')
            self.apply.set_label(text)
            self.msg.set_text(msg or '')
            self.msg.set_visible(bool(msg))
        def choose(self,btn,key):
            if self.busy or not self.refresh():return
            self.restored=False
            self.selected=key
            self.show()
        def on_close(self,*_):
            if self.busy=='apply':return True
            self.cancelled.set()
            self.saved_sample=None
            if self.process and self.process.poll() is None:
                try:self.process.terminate()
                except OSError:pass
            return False
        def close(self,*_):self.win.close()
        def run(self,what,job):
            if self.busy:return
            self.busy=what
            self.t0=time.monotonic()
            self.show('')
            def worker():
                try:answer=job()
                except Exception as e:answer=('error',str(e))
                GLib.idle_add(self.done,what,answer)
            threading.Thread(target=worker,daemon=True).start()
            GLib.timeout_add(80,self.progress,what,self.t0)
        def progress(self,what,t0):
            if self.cancelled.is_set() or self.busy!=what or self.t0!=t0:return False
            if what in ('record','play'):
                t=max(0,time.monotonic()-t0)
                self.bar.set_fraction(min(1.0,t/6))
            else:self.bar.pulse()
            return True
        def capture(self):
            idle()
            getmic()
            if self.cancelled.is_set():raise RuntimeError('cancel')
            active,saved,_=sysinfo()
            if profile_action(active,saved,self.selected)!='ready':
                raise RuntimeError('changed')
            before=applied_count() if active=='eans' else None
            args=['/usr/bin/ffmpeg','-nostdin','-v','error','-f','pulse','-sample_rate','44100','-channels','1',
                  '-fragment_size','1764','-i',MIC,'-t','6','-ac','1','-ar','44100','-f','s16le','pipe:1']
            with sp.Popen(args,stdin=sp.DEVNULL,stdout=sp.PIPE,stderr=sp.DEVNULL) as p:
                self.process=p
                if self.cancelled.is_set():p.terminate()
                try:raw=p.communicate(timeout=12)[0]
                except sp.TimeoutExpired:
                    p.kill()
                    p.wait()
                    raise
                if p.returncode or len(raw)%2 or not (5.7*88200<=len(raw)<=6.1*88200):
                    raise RuntimeError('capture')
            after=applied_count() if active=='eans' else None
            return ('sample',(preview(raw),before,after))
        def record_now(self,*_):
            if self.busy or not self.refresh():return
            if profile_action(self.active,self.on_disk,self.selected)!='ready':return
            self.clear_sample()
            self.note.set_text(tr('Recording the active Mic1 input…','Запись с активного входа Mic1…'))
            self.run('record',self.capture)
        def play(self,*_):
            if self.busy or not self.refresh():return
            if profile_action(self.active,self.on_disk,self.selected)!='ready':return
            raw=self.saved_sample
            def play_job():
                idle()
                if self.cancelled.is_set():raise RuntimeError('cancel')
                with sp.Popen(['/usr/bin/paplay','--raw','--format=s16le','--rate=44100','--channels=1'],
                              stdin=sp.PIPE,stdout=sp.DEVNULL,stderr=sp.DEVNULL) as p:
                    self.process=p
                    if self.cancelled.is_set():p.terminate()
                    try:p.communicate(input=raw,timeout=12)
                    except sp.TimeoutExpired:
                        p.kill()
                        p.wait()
                        raise
                    if p.returncode:raise RuntimeError('play')
                return ('played',None)
            if raw:self.run('play',play_job)
        def apply_now(self,*_):
            key=self.selected
            if self.busy or not self.refresh():return
            action=profile_action(self.active,self.on_disk,key)
            if action=='restart':
                confirm=Gtk.MessageDialog(transient_for=self.win,modal=True,message_type=Gtk.MessageType.QUESTION,
                    buttons=Gtk.ButtonsType.NONE,text=tr('Restart Daisy now?','Перезапустить Daisy?'))
                confirm.format_secondary_text(tr('Save your work first. All open apps will close.','Сначала сохраните работу. Приложения закроются.'))
                confirm.add_button(tr('Cancel','Отмена'),Gtk.ResponseType.CANCEL)
                confirm.add_button(tr('Restart','Перезапуск'),Gtk.ResponseType.OK)
                confirm.set_default_response(Gtk.ResponseType.CANCEL)
                reply=confirm.run()
                confirm.destroy()
                if reply==Gtk.ResponseType.OK and self.refresh():
                    self.run('reboot',lambda:('reboot',sp.run(['/usr/bin/systemctl','reboot'],stdin=sp.DEVNULL,capture_output=True,timeout=14).returncode))
                return
            if action!='save':return
            def apply_job():
                idle()
                # System authentication is handled by the desktop agent.
                p=sp.run(['/usr/bin/pkexec','--disable-internal-agent',str(SYS/'select-profile'),key],
                         stdin=sp.DEVNULL,capture_output=True,timeout=210)
                msg=p.stderr.decode('utf8','replace').lower()
                if p.returncode in (126,127):raise RuntimeError('auth')
                if p.returncode:
                    if 'calibration' in msg or 'vendor partition' in msg:raise RuntimeError('factory')
                    if 'low battery' in msg:raise RuntimeError('battery')
                    if 'audio busy' in msg:raise RuntimeError('busy')
                    raise RuntimeError('save')
                return ('saved',key)
            self.run('apply',apply_job)
        def done(self,what,result):
            if self.cancelled.is_set():return False
            self.process=None
            self.busy=''
            name,v=result
            self.bar.set_fraction(1.0 if name=='sample' else 0.0)
            old=(self.active,self.on_disk)
            self.active,self.on_disk,self.verified=sysinfo()
            changed=old!=(self.active,self.on_disk)
            if changed:
                self.clear_sample()
                self.restored=False
            msg=None
            if name=='sample':
                if changed or profile_action(self.active,self.on_disk,self.selected)!='ready':
                    self.clear_sample()
                    msg=tr('Profile changed. Sample discarded.', 'Профиль изменился. Проба удалена.')
                else:
                    (self.saved_sample,pk,gain),before,after=v
                    if self.active=='eans':
                        self.dsp_result=dsp_message(before,after,self.verified)
                    self.note.set_text(tr('Peak %.1f dBFS · playback %+.1f dB','Пик %.1f дБFS · прослушивание %+.1f дБ')%(pk,gain))
            if name=='saved':
                self.clear_sample()
                if self.on_disk==v:
                    self.selected=v
                    self.restored=old[0]==self.active==v and old[1]!=v
                else:
                    msg=tr('Could not verify the saved profile.', 'Не удалось подтвердить сохранение профиля.')
            if self.on_disk=='unknown':
                self.selected='stock'
            if name=='reboot' and v:msg=tr('Restart from the power menu.','Используйте меню питания.')
            if name=='error':
                if what=='record':
                    self.note.set_text(tr('No sample recorded.','Проба не записана.'))
                msg={'busy':tr('Close camera and audio apps, then retry.','Закройте камеру и приложения со звуком.'),
                     'changed':tr('Profile changed. Check your choice.', 'Профиль изменился. Проверьте выбор.'),
                     'factory':tr('Factory settings did not match. Use another profile.','Заводские параметры не подошли. Выберите другой профиль.'),
                     'auth':tr('System approval was not granted.','Нет подтверждения от системы.'),
                     'source':tr('Mic1 unavailable. Select HiFi audio.','Вход Mic1 недоступен. Выберите HiFi.'),
                     'quiet':tr('No signal. Try speaking closer.','Нет сигнала. Подойдите ближе.'),
                     'battery':tr('Charge the phone above 30% first.','Сначала зарядите телефон выше 30%.'),
                     'save':tr('Profile not confirmed. Check the installed system.','Профиль не подтверждён. Проверьте систему.'),
                     }.get(v,tr('Could not finish. Check the audio device.','Не удалось завершить. Проверьте аудиоустройство.'))
            self.show(msg)
            return False

    class App(Gtk.Application):
        def do_activate(self):
            if not self.get_windows():self.view=Window(self)
            self.view.win.present()
    return App(application_id='org.daisy.Microphone',flags=Gio.ApplicationFlags.FLAGS_NONE).run(['org.daisy.Microphone'])

if __name__=='__main__':
    if os.geteuid()==0:raise SystemExit('Start in the regular desktop session')
    sys.exit(graphical())
