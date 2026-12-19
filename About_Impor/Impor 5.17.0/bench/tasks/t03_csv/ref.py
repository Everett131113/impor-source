import csv, io
rows = list(csv.reader(io.StringIO("sku,qty\nA,3\nB,5\nA,2\nB,1")))
agg, order = {}, []
for r in rows[1:]:
    k, v = r[0], int(r[1])
    if k not in agg:
        agg[k] = 0
        order.append(k)
    agg[k] += v
for k in order:
    print(k + "=" + str(agg[k]))