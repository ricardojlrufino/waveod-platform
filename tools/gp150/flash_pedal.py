"""Write a firmware image to the GP-150 over its USB MIDI port (core/flash.py). Nothing is sent unless the generator
first reproduces the reference capture of a real update (paths.py: FLASH_CAPTURE, FLASH_REF_BIN).
--fast sends only what differs from the last image this tool wrote (docs/gp150/partial_update.md).
    .local/venv/bin/python tools/gp150/flash_pedal.py flash IMAGE.bin [--enter] [--yes] [--fast | --previous OLD.bin]
    .local/venv/bin/python tools/gp150/flash_pedal.py hello                          (read-only)
    .local/venv/bin/python tools/gp150/flash_pedal.py golden CAPTURE.pcapng IMAGE.bin
"""
import argparse
import os
import sys
import time

from core import flash, htfw
import paths


def _flash_golden(log=print):
    """the generator against the reference capture; nothing is sent to a pedal without this"""
    for p, what in ((paths.FLASH_CAPTURE, 'reference capture ($GP150_FLASH_CAPTURE)'),
                    (paths.FLASH_REF_BIN, 'image flashed in it ($GP150_paths.FLASH_REF_BIN)')):
        if not os.path.exists(p):
            raise SystemExit('flash: %s not found: %s' % (what, p))
    ok, det = flash.golden(paths.FLASH_CAPTURE, htfw.Firmware(open(paths.FLASH_REF_BIN, 'rb').read()))
    if not ok:
        raise SystemExit('flash: golden test FAILED, refusing to talk to the pedal:\n' + det)
    log('golden test: ' + det)


def cmd_flash_golden(a):
    ok, det = flash.golden(a.capture, htfw.Firmware(open(a.fw, 'rb').read()))
    print(('ok: ' if ok else 'FAILED: ') + det)
    return 0 if ok else 1


def _flash_device(wait=15.0):
    try:
        return flash.open_device(wait)
    except flash.DeviceError as e:
        raise SystemExit('flash: %s' % e)


def _trace_file(tag):
    work = paths.TRACES
    os.makedirs(work, exist_ok=True)
    return os.path.normpath(os.path.join(work, '%s-%s.txt' % (tag, time.strftime('%Y%m%d-%H%M%S'))))


def cmd_flash_hello(a):
    """SYNC + open, what the Suite sends on connect: read-only, works in both modes"""
    dev = _flash_device()
    tr = _trace_file('hello')
    print('pedal %s on %s (trace %s)' % (flash.pedal_usb(), dev, tr))
    with open(tr, 'w') as t:
        link = flash.Link(dev, trace=t)
        try:
            if not link.sync():
                print('no answer to SYNC'); return 1
            print('SYNC answered')
            m = link.transact('open', flash.msg_open(), 0x1070)
            print('open answered: grp %04x cmd %04x body %s' % (m[0], m[1], m[2].hex(' ')))
            link._pump(0.5)
            extra = link.drain_messages()
            if extra:
                print('%d more message(s) from the pedal: %s' % (len(extra), ', '.join(p.hex(' ')[:40] for _, p in extra)))
        finally:
            link.close()
    return 0


def cmd_flash(a):
    blob = open(a.fw, 'rb').read()
    fw = htfw.Firmware(blob)
    flash.check_image(fw)
    print('image %s: %s %s, sections %s, CRCs ok' % (os.path.basename(a.fw), fw.model, fw.version,
                                                     ' '.join('%s:%#x' % (s.tag, s.len) for s in fw.sections)))
    _flash_golden()
    previous = None
    if a.fast or a.previous:
        old = a.previous or paths.ON_PEDAL
        if os.path.exists(old):
            previous = htfw.Firmware(open(old, 'rb').read())
        elif a.previous:
            raise SystemExit('flash: not found: %s' % old)
        else:
            print('flash: no record of what is on the pedal: sending the whole image')
    mode = flash.pedal_usb()
    if mode not in (flash.PID_NORMAL, flash.PID_BOOT):
        raise SystemExit('flash: pedal not found on USB (or unknown mode %s)' % mode)
    if mode == flash.PID_NORMAL and not a.enter:
        raise SystemExit('flash: the pedal is in normal mode. Add --enter to send it into update mode first, '
                         'or enter update mode with the footswitch at power-on.')
    dev = _flash_device()
    todo = flash.sections(fw) if previous is None else flash.partial_sections(fw, previous)
    total = sum((len(d) + flash.BLOCK - 1) // flash.BLOCK for _, d in todo)
    if previous is not None:
        print('partial update: assumes the pedal holds %s. If another program wrote to it since, stop and '
              'flash without --fast' % (a.previous or 'the last image written by this tool'))
    print('pedal: %s on %s; %d blocks of 4 KB to send (~%d min)' % (
        'normal' if mode == flash.PID_NORMAL else 'bootloader', dev, total, max(1, total * 0.14 // 60 + 1)))
    if not a.yes:
        if input('write this firmware to the pedal? type "yes": ').strip().lower() != 'yes':
            raise SystemExit('cancelled')
    tr = _trace_file('flash')
    print('trace: %s' % tr)
    with open(tr, 'w') as t:
        if mode == flash.PID_NORMAL:
            print('asking the pedal to enter update mode')
            if not flash.enter_update(blob, dev, trace=t):
                raise SystemExit('flash: the pedal did not come back in update mode (84ef:0187) within 20 s')
            dev = _flash_device()
            print('pedal in update mode on %s' % dev)
            time.sleep(2.0)

        last = [0.0]

        def progress(done, total, tag, elapsed):
            now = time.monotonic()
            if now - last[0] < 1.0 and done != total:
                return
            last[0] = now
            if tag == 'BT/PD':
                print('\r  BT/PD: %3d%%                                  ' % done, end='', flush=True)
            else:
                eta = elapsed / done * (total - done) if done else 0
                print('\r  %s  %4d/%d blocks  %5.1f%%  %3.0f s left ' % (tag, done, total, 100.0 * done / total, eta),
                      end='', flush=True)

        # from here on the pedal's content is unknown until the update ends well
        if os.path.exists(paths.ON_PEDAL):
            os.remove(paths.ON_PEDAL)
        try:
            ok = flash.flash(fw, dev, log=lambda s: print('\n' + s), trace=t, progress=progress, previous=previous)
        except Exception as e:
            print()
            raise SystemExit('flash: FAILED: %s\nThe bootloader is never written by an update: power-cycle the pedal '
                             '(it comes back in update mode) and run flash_pedal.py flash again. Trace: %s' % (e, tr))
    print()
    print('waiting for the pedal to come back in normal mode')
    for _ in range(120):
        if flash.pedal_usb() == flash.PID_NORMAL:
            if ok:
                with open(paths.ON_PEDAL, 'wb') as f:
                    f.write(blob)
            print('done: pedal back in normal mode (84ef:0186)')
            return 0
        time.sleep(1)
    print('the pedal did not come back in normal mode within 2 minutes (USB: %s)' % flash.pedal_usb())
    return 0 if ok else 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = p.add_subparsers(dest='cmd', required=True)
    s = sp.add_parser('flash', help='write a firmware image to the pedal')
    s.add_argument('fw')
    s.add_argument('--enter', action='store_true', help='send a pedal in normal mode into update mode first')
    s.add_argument('--yes', action='store_true', help='do not ask')
    g = s.add_mutually_exclusive_group()
    g.add_argument('--fast', action='store_true', help='send only what differs from the last image this tool wrote')
    g.add_argument('--previous', metavar='OLD.bin', help='send only what differs from OLD.bin, the image on the pedal')
    s.set_defaults(f=cmd_flash)
    s = sp.add_parser('golden', help='compare the generated update with a USB capture of a real one')
    s.add_argument('capture')
    s.add_argument('fw')
    s.set_defaults(f=cmd_flash_golden)
    s = sp.add_parser('hello', help='SYNC + open on the pedal')
    s.set_defaults(f=cmd_flash_hello)
    a = p.parse_args()
    return a.f(a)


if __name__ == '__main__':
    sys.exit(main())
