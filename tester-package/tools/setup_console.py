"""One-time console setup for the ps5-fg tester builds, over the console's FTP server:
  - puts the settings file at /data/ps5-mvfg/config.ini (from ../config.ini.example; an existing one is kept),
  - with a DLL path (the 30->60 build only): copies YOUR Lossless.dll (Lossless Scaling 3.2.2.0, from your Steam
    copy) to /data/ps5-lsfg/Lossless.dll (checked here first: other versions are refused - the payload checks it
    again). The 40->120 build does not need it.

usage: python setup_console.py <console-ip> [<path to Lossless.dll>] [--port 2121]
       python setup_console.py <console-ip> --config [reset]   (show the settings, or put the example back)
       python setup_console.py <console-ip> --flags list | set NAME | clear NAME   (the old /data/ps5-fg-* folders)
       python setup_console.py <console-ip> --uninstall     (removes /data/ps5-* and /data/ps5-mvfg)
"""
import ftplib, io, os, sys

DLL_SIZE, DLL_FNV = 7521280, 0xF472BFAC9B8E3813
CONFIG_DIR, CONFIG = "/data/ps5-mvfg", "/data/ps5-mvfg/config.ini"
EXAMPLE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "config.ini.example")

args = [x for x in sys.argv[1:]]
port = 2121
if "--port" in args:
    i = args.index("--port"); port = int(args[i + 1]); del args[i:i + 2]
if len(args) < 1:
    sys.exit(__doc__)
host = args[0]

def fnv(d):
    h = 0xCBF29CE484222325
    for b in d:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h

def connect():
    f = ftplib.FTP()
    f.connect(host, port, timeout=20)
    f.login()
    f.set_pasv(True)
    return f

def data_entries(f, path="/data"):
    lines = []
    try:
        f.retrlines("LIST " + path, lines.append)
    except ftplib.error_perm:
        return []
    return [(l[0], l.split()[-1]) for l in lines if l.strip()]

def put_config(f, overwrite):
    if "ps5-mvfg" not in [n for t, n in data_entries(f)]:
        f.sendcmd("MKD " + CONFIG_DIR)
    if not overwrite and "config.ini" in [n for t, n in data_entries(f, CONFIG_DIR)]:
        print(CONFIG + ": kept (already there)")
        return
    f.storbinary("STOR " + CONFIG, io.BytesIO(open(EXAMPLE, "rb").read()))
    print(CONFIG + ": written")

cmd = args[1] if len(args) > 1 else ""

if cmd == "--config":
    f = connect()
    if len(args) > 2 and args[2] == "reset":
        put_config(f, True)
    else:
        try:
            f.retrlines("RETR " + CONFIG, print)
        except ftplib.error_perm:
            print(CONFIG + ": not there (run this script without --config to put it there)")
    f.quit()
    sys.exit(0)

if cmd == "--flags":
    f = connect()
    present = sorted(n for t, n in data_entries(f) if t == "d" and n.startswith("ps5-fg-"))
    if len(args) < 3 or args[2] == "list":
        print("settings:", " ".join(p[8:] for p in present) or "(none)")
    elif args[2] in ("set", "clear") and len(args) > 3:
        name = "ps5-fg-" + args[3]
        if args[2] == "set":
            print(name + ": already set" if name in present else f.sendcmd("MKD /data/" + name))
        else:
            print(f.sendcmd("RMD /data/" + name) if name in present else name + ": was not set")
    else:
        sys.exit(__doc__)
    f.quit()
    sys.exit(0)

if cmd == "--uninstall":
    f = connect()
    for t, n in data_entries(f):
        if not n.startswith("ps5-") and n != "ps5-mvfg":
            continue
        path = "/data/" + n
        if t == "d":
            sub = []
            try:
                f.retrlines("LIST " + path, sub.append)
            except ftplib.error_perm:
                pass
            for l in sub:
                if l.strip() and l[0] != "d":
                    try:
                        f.delete(path + "/" + l.split()[-1])
                    except ftplib.error_perm:
                        pass
            f.sendcmd("RMD " + path)
        else:
            f.delete(path)
        print("removed", path)
    f.quit()
    sys.exit(0)

dll = None
if cmd:
    dll = open(cmd, "rb").read()
    if len(dll) != DLL_SIZE or fnv(dll) != DLL_FNV:
        sys.exit("This Lossless.dll (%d bytes, id %016x) is not Lossless Scaling 3.2.2.0's (%d bytes, id %016x). "
                 "Only that version is supported." % (len(dll), fnv(dll), DLL_SIZE, DLL_FNV))
    print("Lossless.dll: Lossless Scaling 3.2.2.0 - OK")
f = connect()
put_config(f, False)
if dll is not None:
    if "ps5-lsfg" not in [n for t, n in data_entries(f)]:
        f.sendcmd("MKD /data/ps5-lsfg")
    f.storbinary("STOR /data/ps5-lsfg/Lossless.dll", io.BytesIO(dll))
    print("copied to /data/ps5-lsfg/Lossless.dll")
f.quit()
print("done - see README.md for how to start it")
