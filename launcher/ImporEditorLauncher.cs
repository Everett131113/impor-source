// Impor 编辑器启动器（薄壳）—— 5.18
// 作用：让「拖到快捷方式上 / 双击 .impor」显示为「用Impor打开」，
// 并把拖进来的文件路径交给原生终端编辑器 impor_native.exe editor 打开。
//
// 5.18 起不再经过 pythonw + tkinter GUI：Impor 自己的终端编辑器接管，
// 因此本 exe 只负责转交参数，整条链上没有 CPython。
using System;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Windows.Forms;

[assembly: System.Reflection.AssemblyTitle("Impor")]
[assembly: System.Reflection.AssemblyDescription("Impor (I++) 编辑器启动器")]
[assembly: System.Reflection.AssemblyCompany("Impor")]
[assembly: System.Reflection.AssemblyProduct("Impor (I++)")]
[assembly: System.Reflection.AssemblyCopyright("Impor (I++)")]
[assembly: System.Reflection.AssemblyVersion("5.18.0.0")]
[assembly: System.Reflection.AssemblyFileVersion("5.18.0.0")]
[assembly: System.Reflection.AssemblyInformationalVersion("5.18")]

static class ImporLauncher
{
    [STAThread]
    static int Main(string[] args)
    {
        string root = FindRoot();
        if (root == null)
        {
            Fail("没找到 impor_native.exe。\n请确认 Impor 目录是完整的 5.17 版本（根目录应有 impor_native.exe）。");
            return 2;
        }

        string cli = Path.Combine(root, "impor_native.exe");

        ProcessStartInfo psi = new ProcessStartInfo();
        psi.FileName = cli;
        psi.WorkingDirectory = root;
        psi.UseShellExecute = true; // 让 console 程序拥有自己的窗口
        psi.Arguments = "editor" + JoinArgs(args);

        try
        {
            Process.Start(psi);
        }
        catch (Exception ex)
        {
            Fail("启动 Impor 编辑器失败：" + ex.Message);
            return 4;
        }
        return 0;
    }

    // 从 exe 所在目录向上最多三层寻找 impor_native.exe，避免 exe 被放在子目录时失联
    static string FindRoot()
    {
        string dir = Path.GetDirectoryName(Application.ExecutablePath);
        for (int i = 0; i < 4 && !string.IsNullOrEmpty(dir); i++)
        {
            if (File.Exists(Path.Combine(dir, "impor_native.exe"))) return dir;
            dir = Path.GetDirectoryName(dir);
        }
        return null;
    }

    static void Fail(string message)
    {
        MessageBox.Show(message, "Impor", MessageBoxButtons.OK, MessageBoxIcon.Error);
    }

    static string JoinArgs(string[] args)
    {
        if (args == null || args.Length == 0) return "";
        StringBuilder sb = new StringBuilder();
        foreach (string a in args)
        {
            sb.Append(' ');
            sb.Append(Quote(a));
        }
        return sb.ToString();
    }

    // 按 Windows 命令行规则给参数加引号
    static string Quote(string arg)
    {
        if (arg == null) return "\"\"";
        if (arg.Length == 0) return "\"\"";
        bool needQuote = false;
        foreach (char c in arg)
        {
            if (c == ' ' || c == '\t' || c == '"') { needQuote = true; break; }
        }
        if (!needQuote) return arg;

        StringBuilder sb = new StringBuilder();
        sb.Append('"');
        int backslashes = 0;
        foreach (char c in arg)
        {
            if (c == '\\')
            {
                sb.Append('\\');
                backslashes++;
            }
            else if (c == '"')
            {
                sb.Append('\\', backslashes + 1);
                sb.Append('"');
                backslashes = 0;
            }
            else
            {
                sb.Append(c);
                backslashes = 0;
            }
        }
        sb.Append('\\', backslashes);
        sb.Append('"');
        return sb.ToString();
    }
}