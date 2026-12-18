import re
s = "mail bob@acme.com or eve@corp.io today"
print(",".join(re.findall(r"[a-z]+@[a-z.]+", s)))