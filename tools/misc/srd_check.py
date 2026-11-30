# Integrity check of copies of the AppX StateRepository databases (run in WSL by prepare_full_windows.ps1).
# Prints one line per database:  SRD OK <name> | SRD CORRUPT <name>: <why> | SRD UNKNOWN <name>: <why>
import os, re, shutil, sqlite3, sys, tempfile

src = sys.argv[1]
BAD = re.compile(r"malformed|btreeInitPage|invalid page number|Bad ptr map|2nd reference to page|Failed to read|not a database", re.I)
tmp = tempfile.mkdtemp()
for name in ("StateRepository-Machine.srd", "StateRepository-Deployment.srd"):
    p = os.path.join(src, name)
    if not os.path.exists(p):
        print("SRD MISSING", name)
        continue
    shutil.copy(p, os.path.join(tmp, name))
    if os.path.exists(p + "-wal"):
        shutil.copy(p + "-wal", os.path.join(tmp, name + "-wal"))
    why = None
    unknown = None
    try:
        con = sqlite3.connect(os.path.join(tmp, name))
        try:
            rows = [r[0] for r in con.execute("pragma integrity_check(30)").fetchall()]
            hits = [r for r in rows if BAD.search(r)]
            if hits:
                why = hits[0][:120]
            elif rows != ["ok"]:
                unknown = rows[0][:120]
        except sqlite3.DatabaseError as e:
            if BAD.search(str(e)):
                why = str(e)[:120]
            else:
                unknown = str(e)[:120]
        if why is None:
            for (t,) in con.execute("select name from sqlite_master where type='table'").fetchall():
                try:
                    con.execute('select count(*) from "%s"' % t).fetchone()
                except sqlite3.DatabaseError as e:
                    if BAD.search(str(e)):
                        why = "table %s: %s" % (t, str(e)[:80])
                        break
        npk = None
        try:
            npk = con.execute("select count(*) from Package").fetchone()[0]
        except sqlite3.DatabaseError:
            pass
        con.close()
    except sqlite3.DatabaseError as e:
        why = str(e)[:120] if BAD.search(str(e)) else None
        unknown = None if why else str(e)[:120]
        npk = None
    size = os.path.getsize(p)
    if why:
        print("SRD CORRUPT %s: %s" % (name, why))
    elif unknown:
        print("SRD UNKNOWN %s (%d bytes, packages=%s): %s" % (name, size, npk, unknown))
    else:
        print("SRD OK %s (%d bytes, packages=%s)" % (name, size, npk))
shutil.rmtree(tmp, ignore_errors=True)
