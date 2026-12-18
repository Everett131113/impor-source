import datetime
a = datetime.date(2026, 1, 1)
b = datetime.date(2026, 12, 18)
print((b - a).days)
print(b.strftime("%A"))
c = b + datetime.timedelta(days=14)
print(c.year * 10000 + c.month * 100 + c.day)