import serial,sys,time
p=serial.Serial(); p.port='/dev/ttyUSB0'; p.baudrate=115200; p.timeout=.1; p.dtr=False; p.rts=False; p.open()
p.rts=True; time.sleep(.1); p.rts=False
plan=[(float(a.split(':')[0]),a.split(':')[1]) for a in sys.argv[2:]]; t=time.time()
while time.time()-t<float(sys.argv[1]):
    if plan and time.time()-t>plan[0][0]: p.write(plan.pop(0)[1].encode())
    l=p.readline()
    if l: print('%.1f'%(time.time()-t),l.decode('utf8','replace').rstrip(),flush=True)
