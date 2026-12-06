#!/usr/bin/env python3
"""Drag the reference calculator in QEMU, wait for screen changes and save evidence."""
import argparse
import json
import pathlib
import re
import subprocess
import tempfile
import time

from PIL import Image
from test_zr_soft_qemu import Qmp

def run(iso, out, steps, expect_load=True, step_ms=55):
    out.mkdir(parents=True, exist_ok=True)
    log = out / 'serial.log'
    with tempfile.TemporaryDirectory() as tmp:
        sock = tmp + '/qmp'
        cmd = ['qemu-system-x86_64', '-accel', 'tcg', '-cpu', 'max', '-M', 'q35',
               '-smp', '1', '-m', '1536', '-boot', 'd', '-cdrom', str(iso),
               '-vga', 'none', '-device', 'virtio-vga', '-device', 'qemu-xhci,id=xhci',
               '-device', 'usb-mouse,bus=xhci.0', '-net', 'none', '-display', 'none',
               '-serial', 'file:' + str(log), '-qmp', 'unix:' + sock + ',server,nowait',
               '-no-reboot', '-no-shutdown']
        with subprocess.Popen(cmd, stderr=subprocess.DEVNULL) as guest:
            try:
                q = Qmp(sock)
                end = time.monotonic() + 60
                while time.monotonic() < end:
                    if log.exists() and b'ZR PERF:' in log.read_bytes(): break
                    time.sleep(.15)
                else: raise RuntimeError('desktop not ready')
                def shot():
                    f = tmp + '/view.ppm'
                    q.cmd('screendump', filename=f)
                    with Image.open(f) as im: return im.convert('RGB')
                def move(dx, dy):
                    ev = [{'type':'rel','data':{'axis':k,'value':v}} for k,v in (('x',dx),('y',dy)) if v]
                    if ev: q.cmd('input-send-event', events=ev)
                def press(down):
                    q.cmd('input-send-event', events=[{'type':'btn','data':{'button':'left','down':down}}])
                im = shot(); w,h = im.size; im.save(out/'rest.png')
                created = re.search(rb"Window Created: 'Calculator'.*?X:\s*(\d+) Y:\s*(\d+)", log.read_bytes())
                if not created: raise RuntimeError('missing reference Calculator')
                x,y = int(created[1])-8,int(created[2])-44
                # Use a saturated red pixel inside the left control as a visual anchor.
                def dot(im):
                    roi=(x+10,y+10,x+steps+45,y+38)
                    for j in range(roi[1],roi[3]):
                        for i in range(roi[0],roi[2]):
                            r,g,b=im.getpixel((i,j))
                            if r>210 and 65<g<135 and 45<b<130: return (i,j)
                    raise RuntimeError('titlebar anchor not visible')
                anchor=dot(im)
                def wait_position(delta):
                    expected = (anchor[0] + delta, anchor[1])
                    deadline = time.monotonic() + 3
                    while time.monotonic() < deadline:
                        current = shot()
                        if dot(current) == expected:
                            return current
                        time.sleep(.04)
                    raise RuntimeError(f'drag target not displayed: expected {expected}, saw {dot(current)}')
                # Home against the top-left boundary: relative USB packets are capped.
                for _ in range((max(w,h)//60)+2):
                    move(-65,-65);time.sleep(.025)
                tx,ty=x+260,y+22
                for i in range(0,max(tx,ty),40):
                    move(min(40,max(0,tx-i)),min(40,max(0,ty-i)));time.sleep(.045)
                time.sleep(.2); press(True);time.sleep(.22)
                im=shot(); im.save(out/'before.png')
                if dot(im)!=anchor: raise RuntimeError('unexpected window position before drag')
                for i in range(steps):
                    move(1,0);time.sleep(step_ms / 1000)
                    if i + 1 == steps // 2:
                        wait_position(i + 1).save(out/'during.png')
                wait_position(steps);press(False);time.sleep(.35)
                im=shot(); im.save(out/'after.png'); result=dot(im)
                if result!=(anchor[0]+steps,anchor[1]): raise RuntimeError(f'wrong final position: {anchor} -> {result}')
                print(json.dumps({'initial_frame':[x,y],'final_frame':[x+steps,y],'steps':steps}))
                data = log.read_bytes()
                if expect_load and b'[ZRREF] load started' not in data: raise RuntimeError('background load was not observed')
                if not re.search(rb'drag sample-to-render n=[1-9]\d* .*?p99=\d+', data):
                    raise RuntimeError('no drag timing samples')
            finally:
                guest.terminate()

if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('iso',type=pathlib.Path);p.add_argument('output',type=pathlib.Path)
    p.add_argument('--steps',type=int,default=110,choices=range(1,201),metavar='1..200')
    p.add_argument('--step-ms',type=int,default=55,choices=range(2,201),metavar='2..200',help='delay between 1 px mouse steps; 8 approximates a 125 Hz mouse')
    p.add_argument('--no-load',action='store_true',help='image was built with ZARQAA_RENDER_REFERENCE_LOAD=0')
    a=p.parse_args();run(a.iso.resolve(),a.output.resolve(),a.steps,not a.no_load,a.step_ms)
