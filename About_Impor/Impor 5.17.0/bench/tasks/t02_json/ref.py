import json
d = json.loads('{"name":"Impor","tags":["a","b"],"ver":5}')
d["ver"] = 6
d["tags"].append("c")
print(d["name"] + " " + ",".join(d["tags"]) + " " + str(d["ver"]))