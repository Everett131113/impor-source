// launcher/ImporStudio.cs —— Impor Studio 服务端 + 窗口壳（不依赖 Python）
//
// 结构：
//   Impor.exe（本程序）
//     ├─ TcpListener 127.0.0.1:7717  手写最小 HTTP/1.1（不依赖 http.sys / URLACL）
//     ├─ 静态页 GET /            → studio\ui\index.html
//     ├─ API  /api/tree|read|save|run|build
//     └─ 启动 Edge --app=... 无地址栏窗口，关窗即退出
//
// 界面全部是 HTML/CSS/JS，编译与执行仍走 impor_native.exe（Impor 自举，无 CPython）。
//
// 编译：
//   csc /target:winexe /codepage:65001 /out:Impor.exe launcher\ImporStudio.cs

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;

namespace ImporStudio
{
    static class Program
    {
        static string root;
        static int port = 7717;
        static readonly Encoding Utf8 = new UTF8Encoding(false);

        [STAThread]
        static void Main(string[] args)
        {
            root = FindRoot();
            if (!File.Exists(Path.Combine(root, "impor_native.exe")))
            {
                Console.Error.WriteLine("找不到 impor_native.exe：" + root);
                return;
            }

            TcpListener srv = null;
            for (int p = 7717; p <= 7726 && srv == null; p++)
            {
                try
                {
                    TcpListener t = new TcpListener(IPAddress.Loopback, p);
                    t.Start();
                    srv = t;
                    port = p;
                }
                catch (Exception) { }
            }
            if (srv == null) return;

            Thread th = new Thread(AcceptLoop);
            th.IsBackground = true;
            th.Start(srv);

            LaunchEdge();

            // 服务端靠后台线程活着；主线程等 Edge 退出
            try
            {
                if (edgeProc != null) edgeProc.WaitForExit();
                else Thread.Sleep(Timeout.Infinite);
            }
            catch (Exception) { }
            Environment.Exit(0);
        }

        static Process edgeProc;

        static void LaunchEdge()
        {
            string[] cand = {
                @"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
                @"C:\Program Files\Microsoft\Edge\Application\msedge.exe"
            };
            string edge = null;
            foreach (string c in cand) if (File.Exists(c)) { edge = c; break; }
            if (edge == null) return;

            string profile = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "ImporStudio", "profile");
            Directory.CreateDirectory(profile);

            string a = "--app=http://127.0.0.1:" + port + "/"
                     + " --start-maximized"
                     + " --user-data-dir=\"" + profile + "\""
                     + " --no-first-run --no-default-browser-check"
                     + " --disable-features=Translate,msEdgeSidebar,msImplicitSignin"
                     + " --disable-sync";

            try
            {
                ProcessStartInfo psi = new ProcessStartInfo(edge, a);
                psi.UseShellExecute = false;
                edgeProc = Process.Start(psi);
            }
            catch (Exception) { }
        }

        static void AcceptLoop(object o)
        {
            TcpListener srv = (TcpListener)o;
            while (true)
            {
                try
                {
                    TcpClient c = srv.AcceptTcpClient();
                    Thread th = new Thread(HandleClient);
                    th.IsBackground = true;
                    th.Start(c);
                }
                catch (Exception) { Thread.Sleep(20); }
            }
        }

        static void HandleClient(object o)
        {
            TcpClient c = (TcpClient)o;
            try
            {
                using (NetworkStream ns = c.GetStream())
                {
                    ns.ReadTimeout = 30000;
                    string head = ReadHead(ns);
                    if (head == null) return;

                    string[] lines = head.Split(new string[] { "\r\n" }, StringSplitOptions.None);
                    string[] first = lines[0].Split(' ');
                    if (first.Length < 2) return;
                    string method = first[0];
                    string path = first[1];

                    int len = 0;
                    for (int i = 1; i < lines.Length; i++)
                    {
                        if (lines[i].ToLowerInvariant().StartsWith("content-length:"))
                        {
                            int.TryParse(lines[i].Substring(15).Trim(), out len);
                        }
                    }
                    string body = "";
                    if (len > 0)
                    {
                        byte[] buf = new byte[len];
                        int got = 0;
                        while (got < len)
                        {
                            int n = ns.Read(buf, got, len - got);
                            if (n <= 0) break;
                            got += n;
                        }
                        body = Utf8.GetString(buf, 0, got);
                    }

                    Route(ns, method, path, body);
                }
            }
            catch (Exception) { }
            finally
            {
                try { c.Close(); } catch (Exception) { }
            }
        }

        static string ReadHead(NetworkStream ns)
        {
            StringBuilder sb = new StringBuilder();
            byte[] one = new byte[1];
            while (true)
            {
                int n = ns.Read(one, 0, 1);
                if (n <= 0) return null;
                sb.Append((char)one[0]);
                if (sb.Length >= 4 && sb[sb.Length - 1] == '\n' && sb[sb.Length - 2] == '\r'
                    && sb[sb.Length - 3] == '\n' && sb[sb.Length - 4] == '\r')
                    return sb.ToString();
                if (sb.Length > 65536) return null;
            }
        }

        static void Route(NetworkStream ns, string method, string rawPath, string body)
        {
            string path = rawPath;
            string query = "";
            int q = rawPath.IndexOf('?');
            if (q >= 0)
            {
                path = rawPath.Substring(0, q);
                query = rawPath.Substring(q + 1);
            }

            if (path == "/" || path == "/index.html")
            {
                string html = Path.Combine(root, @"studio\ui\index.html");
                if (File.Exists(html)) Send(ns, 200, "text/html; charset=utf-8", File.ReadAllText(html, Utf8));
                else Send(ns, 500, "text/plain; charset=utf-8", "缺少 studio\\ui\\index.html");
                return;
            }

            if (path == "/api/tree")
            {
                StringBuilder sb = new StringBuilder();
                sb.Append("{\"root\":").Append(J(root)).Append(",\"children\":");
                sb.Append(TreeJson(root, 0)).Append("}");
                Send(ns, 200, "application/json; charset=utf-8", sb.ToString());
                return;
            }

            if (path == "/api/read")
            {
                string p = Param(query, "p");
                p = SafePath(p);
                if (p == null || !File.Exists(p)) { Send(ns, 404, "application/json; charset=utf-8", "{\"error\":\"not found\"}"); return; }
                string text = File.ReadAllText(p, Utf8);
                Send(ns, 200, "application/json; charset=utf-8", "{\"path\":" + J(p) + ",\"text\":" + J(text) + "}");
                return;
            }

            if (path == "/api/save" && method == "POST")
            {
                string p = JsonGet(body, "path");
                string text = JsonGet(body, "text");
                p = SafePath(p);
                if (p == null) { Send(ns, 400, "application/json; charset=utf-8", "{\"error\":\"bad path\"}"); return; }
                Directory.CreateDirectory(Path.GetDirectoryName(p));
                File.WriteAllText(p, text, Utf8);
                Send(ns, 200, "application/json; charset=utf-8", "{\"ok\":true,\"path\":" + J(p) + "}");
                return;
            }

            if (path == "/api/run" && method == "POST")
            {
                string p = SafePath(JsonGet(body, "path"));
                if (p == null) { Send(ns, 400, "application/json; charset=utf-8", "{\"error\":\"bad path\"}"); return; }
                string outp; int code;
                RunCli("run \"" + p + "\"", out code, out outp);
                Send(ns, 200, "application/json; charset=utf-8",
                    "{\"code\":" + code + ",\"out\":" + J(outp) + "}");
                return;
            }

            if (path == "/api/build" && method == "POST")
            {
                string p = SafePath(JsonGet(body, "path"));
                if (p == null) { Send(ns, 400, "application/json; charset=utf-8", "{\"error\":\"bad path\"}"); return; }
                string exe = Path.Combine(Path.GetDirectoryName(p),
                    Path.GetFileNameWithoutExtension(p) + ".exe");
                string outp; int code;
                RunCli("build \"" + p + "\" -o \"" + exe + "\"", out code, out outp);
                Send(ns, 200, "application/json; charset=utf-8",
                    "{\"code\":" + code + ",\"exe\":" + J(exe) + ",\"out\":" + J(outp) + "}");
                return;
            }

            if (path == "/api/info")
            {
                string ver = "5.17";
                string vf = Path.Combine(root, "VERSION");
                if (File.Exists(vf)) ver = File.ReadAllText(vf, Utf8).Trim();
                Send(ns, 200, "application/json; charset=utf-8",
                    "{\"root\":" + J(root) + ",\"version\":" + J(ver) + ",\"port\":" + port + "}");
                return;
            }

            Send(ns, 404, "text/plain; charset=utf-8", "404");
        }

        static void RunCli(string args, out int code, out string text)
        {
            code = -1;
            text = "";
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo(Path.Combine(root, "impor_native.exe"));
                psi.Arguments = args;
                psi.WorkingDirectory = root;
                psi.UseShellExecute = false;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                psi.CreateNoWindow = true;
                psi.StandardOutputEncoding = Utf8;
                psi.StandardErrorEncoding = Utf8;

                using (Process p = Process.Start(psi))
                {
                    string o = p.StandardOutput.ReadToEnd();
                    string e = p.StandardError.ReadToEnd();
                    p.WaitForExit(120000);
                    code = p.HasExited ? p.ExitCode : -1;
                    text = (o + (e.Length > 0 ? e : "")).TrimEnd();
                }
            }
            catch (Exception ex)
            {
                text = "启动失败：" + ex.Message;
            }
        }

        static void Send(NetworkStream ns, int code, string type, string body)
        {
            byte[] b = Utf8.GetBytes(body);
            string head = "HTTP/1.1 " + code + " X\r\n"
                        + "Content-Type: " + type + "\r\n"
                        + "Content-Length: " + b.Length + "\r\n"
                        + "Cache-Control: no-store\r\n"
                        + "Connection: close\r\n\r\n";
            byte[] h = Utf8.GetBytes(head);
            ns.Write(h, 0, h.Length);
            ns.Write(b, 0, b.Length);
            ns.Flush();
        }

        // ---------- 工具 ----------

        static string SafePath(string p)
        {
            if (string.IsNullOrEmpty(p)) return null;
            try
            {
                p = p.Replace('/', '\\');
                string full = Path.GetFullPath(Path.IsPathRooted(p) ? p : Path.Combine(root, p));
                string r = Path.GetFullPath(root).TrimEnd('\\') + "\\";
                if (!full.StartsWith(r, StringComparison.OrdinalIgnoreCase)) return null;
                return full;
            }
            catch (Exception) { return null; }
        }

        static string Param(string query, string key)
        {
            if (string.IsNullOrEmpty(query)) return "";
            foreach (string kv in query.Split('&'))
            {
                int i = kv.IndexOf('=');
                if (i <= 0) continue;
                if (kv.Substring(0, i) == key) return Uri.UnescapeDataString(kv.Substring(i + 1));
            }
            return "";
        }

        static string TreeJson(string dir, int depth)
        {
            List<string> items = new List<string>();
            try
            {
                string[] skip = { "_archive_python", "build", ".git", ".impor-cache", "__pycache__", "node_modules", "dist", ".github" };
                if (depth < 4)
                {
                    foreach (string d in Directory.GetDirectories(dir))
                    {
                        string name = Path.GetFileName(d);
                        bool sk = false;
                        foreach (string s in skip) if (s == name) sk = true;
                        if (sk) continue;
                        items.Add("{\"name\":" + J(name) + ",\"path\":" + J(d)
                            + ",\"dir\":true,\"children\":" + TreeJson(d, depth + 1) + "}");
                    }
                }
                foreach (string f in Directory.GetFiles(dir))
                {
                    string ext = Path.GetExtension(f).ToLowerInvariant();
                    if (ext != ".impor" && ext != ".c" && ext != ".md" && ext != ".toml") continue;
                    items.Add("{\"name\":" + J(Path.GetFileName(f)) + ",\"path\":" + J(f)
                        + ",\"dir\":false}");
                }
            }
            catch (Exception) { }
            return "[" + string.Join(",", items.ToArray()) + "]";
        }

        static string J(string s)
        {
            if (s == null) return "null";
            StringBuilder b = new StringBuilder("\"");
            foreach (char c in s)
            {
                if (c == '"') b.Append("\\\"");
                else if (c == '\\') b.Append("\\\\");
                else if (c == '\n') b.Append("\\n");
                else if (c == '\r') b.Append("\\r");
                else if (c == '\t') b.Append("\\t");
                else if (c < 32) b.Append("\\u").Append(((int)c).ToString("x4"));
                else b.Append(c);
            }
            return b.Append("\"").ToString();
        }

        // 极简 JSON 取值：只处理 {"key":"value"} 的字符串字段
        static string JsonGet(string json, string key)
        {
            if (string.IsNullOrEmpty(json)) return "";
            string pat = "\"" + key + "\"";
            int i = json.IndexOf(pat);
            if (i < 0) return "";
            i = json.IndexOf(':', i + pat.Length);
            if (i < 0) return "";
            i++;
            while (i < json.Length && (json[i] == ' ' || json[i] == '\t')) i++;
            if (i >= json.Length || json[i] != '"') return "";
            i++;
            StringBuilder sb = new StringBuilder();
            while (i < json.Length)
            {
                char c = json[i];
                if (c == '\\' && i + 1 < json.Length)
                {
                    char n = json[i + 1];
                    if (n == 'n') sb.Append('\n');
                    else if (n == 'r') sb.Append('\r');
                    else if (n == 't') sb.Append('\t');
                    else if (n == '"') sb.Append('"');
                    else if (n == '\\') sb.Append('\\');
                    else if (n == 'u' && i + 5 < json.Length)
                    {
                        sb.Append((char)Convert.ToInt32(json.Substring(i + 2, 4), 16));
                        i += 4;
                    }
                    else sb.Append(n);
                    i += 2;
                    continue;
                }
                if (c == '"') break;
                sb.Append(c);
                i++;
            }
            return sb.ToString();
        }

        static string FindRoot()
        {
            string dir = Path.GetDirectoryName(System.Windows.Forms.Application.ExecutablePath);
            for (int i = 0; i < 4 && !string.IsNullOrEmpty(dir); i++)
            {
                if (File.Exists(Path.Combine(dir, "impor_native.exe"))) return dir;
                dir = Path.GetDirectoryName(dir);
            }
            return Path.GetDirectoryName(System.Windows.Forms.Application.ExecutablePath);
        }
    }
}