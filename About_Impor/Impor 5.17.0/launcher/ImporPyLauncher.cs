// launcher/ImporPyLauncher.cs —— Impor Studio 启动壳（Python 版 GUI 编辑器）
//
// Impor.exe → pythonw -X utf8 launcher\impor_studio_boot.py [文件]
//
// 引导脚本负责把 pythonw 下为 None 的 stdout/stderr 接到有效流，避免编辑器
// 内部的 print 导致静默崩溃；壳本身只做参数拼装和解释器路径解析。
//
// 编译：csc /target:winexe /codepage:65001 /out:Impor.exe launcher\ImporPyLauncher.cs

using System;
using System.Diagnostics;
using System.IO;
using System.Windows.Forms;

static class ImporLauncher
{
    [STAThread]
    static void Main(string[] argv)
    {
        string root = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
        string py = ResolvePython(root);
        if (py == null)
        {
            MessageBox.Show(
                "找不到 pythonw.exe。\n\n请检查 launcher\\impor_python.txt 里写的路径是否存在。",
                "Impor Studio", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return;
        }

        string boot = Path.Combine(root, @"launcher\impor_studio_boot.py");
        if (!File.Exists(boot))
        {
            MessageBox.Show("缺少引导脚本：" + boot, "Impor Studio",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            return;
        }

        string args = "-X utf8 \"" + boot + "\"";
        foreach (string a in argv)
            args += " \"" + a + "\"";

        try
        {
            ProcessStartInfo psi = new ProcessStartInfo(py, args);
            psi.WorkingDirectory = root;
            psi.UseShellExecute = false;
            psi.CreateNoWindow = true;
            Process.Start(psi);
        }
        catch (Exception ex)
        {
            MessageBox.Show("启动失败：" + ex.Message, "Impor Studio",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
    }

    static string ResolvePython(string root)
    {
        string txt = Path.Combine(root, @"launcher\impor_python.txt");
        if (File.Exists(txt))
        {
            try
            {
                string p = File.ReadAllText(txt).Trim().Trim('"');
                if (p.Length > 0 && File.Exists(p)) return p;
            }
            catch (Exception) { }
        }
        string cand = @"D:\编程软件\python3.11\pythonw.exe";
        if (File.Exists(cand)) return cand;
        return null;
    }
}