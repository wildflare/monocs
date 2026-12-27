# MicroPython の machine モジュールの試験: micropython machine.py qemu|hw （tools/test/micropython/machine.sh から）
#   qemu: QEMU のバス 1 に at24c（0x50）と tmp105（0x48）、SPI0 に w25q32 をつないで
#   hw  : 何もつないでいない実機で（GPIO5・6・18 を使う）
import sys, time, errno, asyncio
import machine
from machine import Pin, I2C, SPI, SoftI2C, SoftSPI, PWM, UART, Timer, Signal

hw = sys.argv[1] == "hw"
fails = 0

def check(name, ok, *info):
    global fails
    if ok:
        print("ok  ", name)
    else:
        fails += 1
        print("NG  ", name, *info)

def raises(exc, f, *a, **k):
    try:
        f(*a, **k)
    except exc as e:
        return e.errno if exc is OSError else True
    return False

# ---- Pin ----
p = Pin("GPIO5", Pin.OUT, value=1)
check("out 1", p() == 1 and p.value() == 1)
p.off(); a = p.value(); p.on(); b = p.value(); p.toggle(); c = p.value(); p(1); d = p()
check("off on toggle call", (a, b, c, d) == (0, 1, 0, 1), a, b, c, d)
check("same pin by number", Pin(5) is p and Pin(p) is p)
check("print", str(p) == 'Pin("GPIO5", mode=OUT)', p)
s = Signal(p, invert=True)
s.on()
check("Signal", p() == 0)
check("GPIO14 is used", raises(ValueError, Pin, 14))
check("GPIO28 no", raises(ValueError, Pin, "GPIO28") and raises(ValueError, Pin, 99))
check("bad mode", raises(ValueError, p.init, 7))
p.init(Pin.IN)
check("in", p.mode() == Pin.IN)

# ---- Timer ----
n = []
t = Timer(-1, period=20, mode=Timer.PERIODIC, callback=lambda t: n.append(time.ticks_ms()))
time.sleep_ms(210)
k = len(n)
check("Timer in sleep", 8 <= k <= 11, k)
e = time.ticks_ms()
while time.ticks_diff(time.ticks_ms(), e) < 200:
    pass
check("Timer in a loop", 7 <= len(n) - k <= 12, len(n) - k)
k = len(n)

async def wait():
    await asyncio.sleep_ms(200)
asyncio.run(wait())
check("Timer in asyncio", 7 <= len(n) - k <= 12, len(n) - k)
t.deinit()
k = len(n)
time.sleep_ms(60)
check("Timer deinit", len(n) == k)
n = []
t = Timer(-1, period=30, mode=Timer.ONE_SHOT, callback=lambda t: n.append(1))
import gc
for i in range(20):
    gc.collect()
    time.sleep_ms(5)
check("Timer one shot", len(n) == 1, len(n))
e = time.ticks_us()
time.sleep_us(3000)
e = time.ticks_diff(time.ticks_us(), e)
check("sleep_us", 3000 <= e < (3300 if hw else 9000), e)

# 待つ関数の間も呼ばれ、時間切れはそのまま
import socket, select, _thread
a = socket.socket(); a.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
a.bind(socket.getaddrinfo("127.0.0.1", 8123)[0][-1]); a.listen(1)
c = socket.socket(); c.connect(socket.getaddrinfo("127.0.0.1", 8123)[0][-1])
d = a.accept()[0]
n = []
t = Timer(-1, period=10, callback=lambda t: n.append(1))
c.settimeout(0.3)
e = time.ticks_ms()
r = raises(OSError, c.recv, 10)
e = time.ticks_diff(time.ticks_ms(), e)
check("socket timeout with Timer", r == errno.ETIMEDOUT or r == errno.EAGAIN, r)
check("socket timeout 0.3 s", 290 <= e <= 400 and 20 <= len(n) <= 35, e, len(n))
def later():
    time.sleep_ms(100); d.send(b"hi")
c.settimeout(5)
n = []
_thread.start_new_thread(later, ())
r = c.recv(10)
check("recv from a thread", r == b"hi" and 6 <= len(n) <= 14, r, len(n))
n = []
p = select.poll(); p.register(c, select.POLLIN)
e = time.ticks_ms()
r = p.poll(200)
e = time.ticks_diff(time.ticks_ms(), e)
check("poll with Timer", r == [] and 190 <= e <= 260 and 13 <= len(n) <= 25, r, e, len(n))
t.deinit(); a.close(); c.close(); d.close()

# ---- I2C ----
i = I2C(1, freq=100000)
check("I2C print", str(i) == "I2C(1, freq=100000)", i)
check("I2C id", raises(ValueError, I2C, 3) and raises(ValueError, I2C, 1, scl=Pin(5)))
I2C("i2c-1", scl=Pin(3), sda="GPIO2", freq=100000)
if not hw:
    check("scan", i.scan() == [0x48, 0x50], i.scan())
    i.writeto_mem(0x50, 0x20, b"\x12\x34\x56")
    check("mem", i.readfrom_mem(0x50, 0x20, 3) == b"\x12\x34\x56", i.readfrom_mem(0x50, 0x20, 3))
    i.writeto(0x50, b"\x21", False)
    check("write without stop, read", i.readfrom(0x50, 2) == b"\x34\x56")
    i.writevto(0x50, (b"\x40", b"ab", b"cd"))
    b = bytearray(4)
    i.readfrom_mem_into(0x50, 0x40, b)
    check("writevto", b == b"abcd", b)
    check("tmp105", i.readfrom_mem(0x48, 2, 2) == b"\x4b\x00")
else:
    check("scan", i.scan() == [], i.scan())
    si = SoftI2C(scl=Pin(6, Pin.IN, Pin.PULL_UP), sda=Pin(5, Pin.IN, Pin.PULL_UP), freq=10000)
    Pin(6).init(Pin.OPEN_DRAIN, Pin.PULL_UP, value=1)
    Pin(5).init(Pin.OPEN_DRAIN, Pin.PULL_UP, value=1)
    check("SoftI2C scan", si.scan() == [], si.scan())
check("no device", raises(OSError, i.readfrom, 0x13, 1) == errno.ENODEV, raises(OSError, i.readfrom, 0x13, 1))
check("no device mem", raises(OSError, i.readfrom_mem, 0x13, 0, 1) == errno.ENODEV)

# ---- SPI ----
sp = SPI(0, baudrate=1000000, polarity=0, phase=0)
check("SPI print", str(sp).startswith("SPI(0, baudrate="), sp)
check("SPI id", raises(ValueError, SPI, 1) and raises(ValueError, SPI, 0, sck=Pin(5)))
b = bytearray(4)
if not hw:
    sp.write_readinto(b"\x9f\0\0\0", b)
    check("w25q32", b[1:] == b"\xef\x40\x16", b)
else:
    data = bytes(12500)
    e = time.ticks_us()
    sp.write(data)
    e = time.ticks_diff(time.ticks_us(), e)
    check("SPI 1MHz 100k bits", 98000 < e < 135000, e)
sp.deinit()
check("SPI after deinit", raises(OSError, sp.write, b"1") == errno.ENODEV)
ss = SoftSPI(baudrate=100000, sck=Pin(5), mosi=Pin(6), miso=Pin(13))
ss.write(b"\x55\x01")
check("SoftSPI", Pin(6)() == 1)
ss.deinit()

check("PWM pin", raises(ValueError, PWM, Pin(5)))
check("UART pins", raises(ValueError, UART, 1))
if hw:
    # ---- irq: 何もつないでいないピンを、中のプルで動かす ----
    ev = []
    q = Pin("GPIO6", Pin.IN, Pin.PULL_DOWN)
    time.sleep_ms(1)
    r = q.irq(lambda pin: ev.append((pin, pin(), r.flags())), Pin.IRQ_RISING | Pin.IRQ_FALLING)
    for v in (Pin.PULL_UP, Pin.PULL_DOWN, Pin.PULL_UP):
        q.init(Pin.IN, v)
        time.sleep_ms(2)
    check("irq both", [x[1:] for x in ev] == [(1, 1), (0, 2), (1, 1)] and ev[0][0] is q, ev)
    ev.clear()
    q.irq(lambda pin: ev.append(time.ticks_us()), Pin.IRQ_FALLING)
    e = time.ticks_us()
    q.init(Pin.IN, Pin.PULL_DOWN)
    while not ev and time.ticks_diff(time.ticks_us(), e) < 100000:
        pass
    check("irq in a loop", len(ev) == 1 and time.ticks_diff(ev[0], e) < 2000, ev, e)
    print("     delay %d us" % time.ticks_diff(ev[0], e))
    ev.clear()
    q.irq(None)
    q.init(Pin.IN, Pin.PULL_UP); q.init(Pin.IN, Pin.PULL_DOWN)
    time.sleep_ms(5)
    check("irq off", ev == [])
    f = asyncio.ThreadSafeFlag()
    q.irq(lambda pin: f.set(), Pin.IRQ_RISING)
    async def main():
        q.init(Pin.IN, Pin.PULL_UP)
        await asyncio.wait_for_ms(f.wait(), 500)
        return True
    check("irq and asyncio", asyncio.run(main()))
    q.irq(None)

    # ---- PWM: 出ている波を、同じピンを読んで測る ----
    def pulse(level):       # 途中からでなく、頭から 1 つ
        machine.time_pulse_us(Pin(18), 1 - level, 100000)
        return machine.time_pulse_us(Pin(18), level, 100000)
    w = PWM("GPIO18", freq=1000, duty_u16=16384)
    hi = pulse(1); lo = pulse(0)
    check("PWM 1kHz 25%", 245 <= hi <= 255 and 745 <= lo <= 755, hi, lo)
    w.freq(50); w.duty_ns(1500000)
    hi = pulse(1)
    check("PWM servo", 1490 <= hi <= 1510 and w.duty_ns() == 1500000 and abs(w.duty_u16() - 4915) < 2, hi, w.duty_u16())
    w.init(freq=1000, duty_u16=16384, invert=1)
    hi = pulse(1)
    check("PWM invert", 745 <= hi <= 755, hi)
    w.deinit()
    check("PWM off", Pin(18)() == 0 and machine.time_pulse_us(Pin(18), 1, 3000) == -2)

    # ---- UART: 自分で送ったものを受ける ----
    for baud in (9600, 115200):
        u = UART(1, baud, tx="GPIO5", rx=5, timeout=100)
        m = bytes(range(64))
        u.write(m)
        time.sleep_ms(3)
        a = u.any(); g = u.read()
        check("UART %d" % baud, a == 64 and g == m, a, g)
        u.write("ab\ncd\n")
        check("UART readline", u.readline() == b"ab\n" and u.readline() == b"cd\n")
        check("UART empty", u.read(1) is None)
        u.deinit()

    # ---- 時間の決まった波 ----
    import neopixel, onewire, dht
    np = neopixel.NeoPixel(Pin(5, Pin.OUT), 100)
    np[0] = (255, 0, 0); np.fill((1, 2, 3))
    e = time.ticks_us()
    np.write()
    e = time.ticks_diff(time.ticks_us(), e)
    check("NeoPixel 100", 2950 <= e <= 3150, e)
    ow = onewire.OneWire(Pin(5))
    check("OneWire nobody", ow.reset() == False and ow.scan() == [])
    check("DHT nobody", raises(OSError, dht.DHT22(Pin(5)).measure) == errno.ETIMEDOUT)
    for x in (5, 6, 13, 18):
        Pin(x, Pin.IN)
print("machine:", "all ok" if not fails else "%d NG" % fails)
sys.exit(1 if fails else 0)
