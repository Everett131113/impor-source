import sqlite3
c = sqlite3.connect(":memory:")
c.execute("CREATE TABLE t(a INTEGER, b TEXT)")
c.execute("INSERT INTO t VALUES(1, 'x')")
c.execute("INSERT INTO t VALUES(2, 'y')")
r = c.execute("SELECT sum(a), count(*) FROM t").fetchone()
print("%d %d" % (r[0], r[1]))