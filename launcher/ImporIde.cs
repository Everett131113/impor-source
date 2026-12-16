// launcher/ImporIde.cs —— Impor Studio（C# WinForms 复刻版，全程不依赖 Python）
//
// 外观对齐原 tkinter 版 impor\editor.py：
//   · 52px 自绘标题栏：I+ 圆角徽标 / Impor Studio / I++ 版本 / 按钮组
//   · Tokyo Night 深色主题（editor_theme.py 的 DARK_THEME 原值）
//   · 左侧资源管理器文件树 · 中间多标签编辑区（行号 + 语法高亮）· 底部输出面板 · 状态栏
//
// 编译：
//   csc /target:winexe /codepage:65001 /r:System.Windows.Forms.dll /r:System.Drawing.dll ^
//       /out:Impor.exe launcher\ImporIde.cs

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace ImporStudio
{
    static class Program
    {
        [STAThread]
        static void Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            string open = args.Length > 0 ? string.Join(" ", args) : "";
            Application.Run(new StudioForm(open));
        }
    }

    // ---------------- 主题 ----------------
    static class T
    {
        public static Color C(string hex) { return ColorTranslator.FromHtml(hex); }

        public static readonly Color Bg = C("#0b0e14");
        public static readonly Color Window = C("#090c11");
        public static readonly Color TitleBar = C("#0c1017");
        public static readonly Color Sidebar = C("#0d1219");
        public static readonly Color Panel = C("#0f141c");
        public static readonly Color PanelAlt = C("#151b24");
        public static readonly Color PanelHead = C("#111823");
        public static readonly Color Hover = C("#1b2432");
        public static readonly Color Border = C("#1c232e");
        public static readonly Color BorderSoft = C("#151b24");
        public static readonly Color Fg = C("#d5dde8");
        public static readonly Color FgBright = C("#eef2f8");
        public static readonly Color Muted = C("#6b7688");
        public static readonly Color MutedDim = C("#4d5666");
        public static readonly Color Accent = C("#7aa2f7");
        public static readonly Color AccentDim = C("#1b2b45");
        public static readonly Color AccentSoft = C("#182437");
        public static readonly Color Green = C("#9ece6a");
        public static readonly Color Orange = C("#ff9e64");
        public static readonly Color Red = C("#f7768e");
        public static readonly Color Yellow = C("#e0af68");
        public static readonly Color Cyan = C("#2ac3de");
        public static readonly Color Purple = C("#bb9af7");
        public static readonly Color Blue = C("#82aaff");
        public static readonly Color CommentCol = C("#556079");
        public static readonly Color EditorBg = C("#0d1117");
        public static readonly Color Gutter = C("#0b0f15");
        public static readonly Color Selection = C("#2a3f5f");
        public static readonly Color TabActive = C("#0d1117");
        public static readonly Color TabInactive = C("#0a0e13");
        public static readonly Color OkBadge = C("#163324");
    }

    // ---------------- 主窗口 ----------------
    class StudioForm : Form
    {
        static readonly Encoding Utf8 = new UTF8Encoding(false);

        string root;
        Panel titleBar;
        Panel sidebar;
        TreeView tree;
        TabControl tabs;
        RichTextBox output;
        Panel status;
        Label lblPos;
        Label lblState;
        SplitContainer mainSplit;
        SplitContainer sideSplit;

        bool dragging;
        Point dragPoint;
        Process running;
        Stopwatch watch;

        public StudioForm(string openFile)
        {
            root = FindRoot();
            Text = "Impor Studio";
            FormBorderStyle = FormBorderStyle.None;
            AutoScaleMode = AutoScaleMode.None;
            StartPosition = FormStartPosition.CenterScreen;
            Size = new Size(1180, 780);
            MinimumSize = new Size(820, 520);
            BackColor = T.Bg;
            DoubleBuffered = true;
            Font = new Font("Microsoft YaHei UI", 9F);
            KeyPreview = true;

            BuildTitleBar();
            BuildBody();
            BuildStatus();

            FillTree();

            if (openFile != null && openFile.Length > 0 && File.Exists(openFile))
                OpenFile(openFile);
            else
                NewTab();

            Shown += delegate
            {
                mainSplit.SplitterDistance = Math.Max(220, (int)(ClientSize.Height * 0.68));
                sideSplit.SplitterDistance = 236;
            };
            FormClosing += OnClosing;
        }

        // ---------- 标题栏 ----------
        void BuildTitleBar()
        {
            titleBar = new Panel();
            titleBar.Dock = DockStyle.Top;
            titleBar.Height = 52;
            titleBar.BackColor = T.TitleBar;
            titleBar.Paint += PaintTitle;
            HookDrag(titleBar);
            titleBar.DoubleClick += delegate { ToggleMax(); };

            // 左组按钮
            int x = 214;
            x = AddBarButton("新建", x, T.Fg, T.PanelAlt, delegate { NewTab(); });
            x = AddBarButton("打开", x, T.Fg, T.PanelAlt, delegate { OpenDialog(); });
            x = AddBarButton("保存", x, T.Fg, T.PanelAlt, delegate { SaveCurrent(false); });
            x += 6;
            x = AddBarButton("▶ 运行", x, T.Green, T.OkBadge, delegate { Run(); });
            x = AddBarButton("⚡ 构建", x, T.Accent, T.AccentSoft, delegate { Build(); });

            // 右侧：字体 / 关于 / 最小化 / 最大化 / 关闭
            int rx = 1180 - 12 - 38 * 3 - 60 - 60 - 8;
            AddBarButton("字体", rx, T.Muted, T.TitleBar, delegate { CycleFont(); }, true);
            AddBarButton("关于", rx + 56, T.Muted, T.TitleBar, delegate { About(); }, true);

            Label min = BarIcon("—", 1180 - 12 - 38 * 3, delegate { WindowState = FormWindowState.Minimized; });
            Label max = BarIcon("□", 1180 - 12 - 38 * 2, delegate { ToggleMax(); });
            Label close = BarIcon("✕", 1180 - 12 - 38, delegate { Close(); });
            close.ForeColor = T.Red;

            Controls.Add(titleBar);
            Controls.Add(min);
            Controls.Add(max);
            Controls.Add(close);
            min.BringToFront(); max.BringToFront(); close.BringToFront();
        }

        int AddBarButton(string text, int x, Color fg, Color bg, EventHandler onClick, bool anchorRight = false)
        {
            Label l = new Label();
            l.Text = text;
            l.AutoSize = false;
            l.Height = 30;
            l.Top = 11;
            l.Left = x;
            l.Width = Math.Max(56, TextRenderer.MeasureText(text, new Font("Microsoft YaHei UI", 9F)).Width + 22);
            l.TextAlign = ContentAlignment.MiddleCenter;
            l.ForeColor = fg;
            l.BackColor = bg;
            l.Font = new Font("Microsoft YaHei UI", 9F);
            l.Cursor = Cursors.Hand;
            if (anchorRight) l.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            Color normal = bg;
            l.MouseEnter += delegate { l.BackColor = T.Hover; };
            l.MouseLeave += delegate { l.BackColor = normal; };
            l.Click += onClick;
            HookDrag(l);
            titleBar.Controls.Add(l);
            return x + l.Width + 6;
        }

        Label BarIcon(string text, int x, EventHandler onClick)
        {
            Label l = new Label();
            l.Text = text;
            l.AutoSize = false;
            l.Size = new Size(38, 52);
            l.Location = new Point(x, 0);
            l.TextAlign = ContentAlignment.MiddleCenter;
            l.ForeColor = T.Muted;
            l.BackColor = T.TitleBar;
            l.Font = new Font("Segoe UI", 10F);
            l.Cursor = Cursors.Hand;
            l.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            l.MouseEnter += delegate { l.BackColor = T.Hover; l.ForeColor = T.FgBright; };
            l.MouseLeave += delegate { l.BackColor = T.TitleBar; l.ForeColor = T.Muted; };
            l.Click += onClick;
            HookDrag(l);
            return l;
        }

        void PaintTitle(object s, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.Clear(T.TitleBar);

            // 圆角徽标
            Rectangle r = new Rectangle(16, 11, 30, 30);
            using (GraphicsPath path = RoundRect(r, 8))
            {
                using (SolidBrush b = new SolidBrush(T.AccentSoft)) g.FillPath(b, path);
                using (Pen p = new Pen(T.Accent, 1.2f)) g.DrawPath(p, path);
            }
            using (Font f = new Font("Consolas", 11F, FontStyle.Bold))
            using (SolidBrush b = new SolidBrush(T.Accent))
                g.DrawString("I+", f, b, 21, 15);

            using (Font f = new Font("Microsoft YaHei UI", 10F, FontStyle.Bold))
            using (SolidBrush b = new SolidBrush(T.FgBright))
                g.DrawString("Impor Studio", f, b, 57, 9);

            using (Font f = new Font("Microsoft YaHei UI", 7.5F))
            using (SolidBrush b = new SolidBrush(T.MutedDim))
                g.DrawString("I++ 5.17  ·  Code Studio", f, b, 58, 30);

            using (Pen p = new Pen(T.Border, 1f))
            {
                g.DrawLine(p, 198, 13, 198, 39);
                g.DrawLine(p, 0, 51, ClientSize.Width, 51);
            }
        }

        static GraphicsPath RoundRect(Rectangle r, int radius)
        {
            GraphicsPath p = new GraphicsPath();
            int d = radius * 2;
            p.AddArc(r.X, r.Y, d, d, 180, 90);
            p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
            p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
            p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
            p.CloseFigure();
            return p;
        }

        void HookDrag(Control c)
        {
            c.MouseDown += delegate(object s, MouseEventArgs e)
            {
                if (e.Button == MouseButtons.Left && WindowState == FormWindowState.Normal)
                {
                    dragging = true;
                    dragPoint = e.Location;
                    // 换算到窗体坐标
                    Point p = c.PointToScreen(e.Location);
                    dragPoint = PointToClient(p);
                }
            };
            c.MouseMove += delegate(object s, MouseEventArgs e)
            {
                if (!dragging) return;
                Point p = PointToScreen(e.Location);
                Location = new Point(p.X - dragPoint.X, p.Y - dragPoint.Y);
            };
            c.MouseUp += delegate { dragging = false; };
        }

        void ToggleMax()
        {
            WindowState = WindowState == FormWindowState.Maximized
                ? FormWindowState.Normal : FormWindowState.Maximized;
        }

        // ---------- 主体 ----------
        void BuildBody()
        {
            sidebar = new Panel();
            sidebar.Dock = DockStyle.Fill;
            sidebar.BackColor = T.Sidebar;

            Panel sideHead = new Panel();
            sideHead.Dock = DockStyle.Top;
            sideHead.Height = 32;
            sideHead.BackColor = T.PanelHead;
            sideHead.Paint += delegate(object s, PaintEventArgs e)
            {
                e.Graphics.Clear(T.PanelHead);
                using (Font f = new Font("Microsoft YaHei UI", 8F, FontStyle.Bold))
                using (SolidBrush b = new SolidBrush(T.Muted))
                    e.Graphics.DrawString("资源管理器", f, b, 12, 9);
            };

            tree = new TreeView();
            tree.Dock = DockStyle.Fill;
            tree.BorderStyle = BorderStyle.None;
            tree.BackColor = T.Sidebar;
            tree.ForeColor = T.Fg;
            tree.Font = new Font("Microsoft YaHei UI", 9F);
            tree.HideSelection = false;
            tree.ShowLines = false;
            tree.ShowPlusMinus = true;
            tree.FullRowSelect = true;
            tree.ItemHeight = 24;
            tree.DrawMode = TreeViewDrawMode.OwnerDrawText;
            tree.DrawNode += delegate(object s, DrawTreeNodeEventArgs e)
            {
                bool sel = (e.State & TreeNodeStates.Selected) != 0;
                using (SolidBrush b = new SolidBrush(sel ? T.AccentDim : T.Sidebar))
                    e.Graphics.FillRectangle(b, e.Node.Bounds);
                Color fg = sel ? T.FgBright : (e.Node.Tag is string ? T.Fg : T.Muted);
                using (SolidBrush b = new SolidBrush(fg))
                    e.Graphics.DrawString(e.Node.Text, tree.Font, b, e.Node.Bounds.X, e.Node.Bounds.Y + 3);
            };
            tree.NodeMouseDoubleClick += delegate(object s, TreeNodeMouseClickEventArgs e)
            {
                string path = e.Node.Tag as string;
                if (path != null && File.Exists(path)) OpenFile(path);
            };

            sidebar.Controls.Add(tree);
            sidebar.Controls.Add(sideHead);

            tabs = new TabControl();
            tabs.Dock = DockStyle.Fill;
            tabs.DrawMode = TabDrawMode.OwnerDrawFixed;
            tabs.ItemSize = new Size(160, 28);
            tabs.SizeMode = TabSizeMode.Fixed;
            tabs.Font = new Font("Microsoft YaHei UI", 9F);
            tabs.DrawItem += DrawTab;
            tabs.MouseDown += delegate(object s, MouseEventArgs e)
            {
                if (e.Button == MouseButtons.Middle)
                {
                    for (int i = 0; i < tabs.TabCount; i++)
                    {
                        if (tabs.GetTabRect(i).Contains(e.Location)) { CloseTab(tabs.TabPages[i]); break; }
                    }
                }
            };

            sideSplit = new SplitContainer();
            sideSplit.Dock = DockStyle.Fill;
            sideSplit.Orientation = Orientation.Vertical;
            sideSplit.SplitterWidth = 1;
            sideSplit.BackColor = T.Border;
            sideSplit.Panel1.Controls.Add(sidebar);
            sideSplit.Panel2.Controls.Add(tabs);

            Panel outHead = new Panel();
            outHead.Dock = DockStyle.Top;
            outHead.Height = 30;
            outHead.BackColor = T.PanelHead;
            outHead.Paint += delegate(object s, PaintEventArgs e)
            {
                e.Graphics.Clear(T.PanelHead);
                using (Font f = new Font("Microsoft YaHei UI", 8F, FontStyle.Bold))
                using (SolidBrush b = new SolidBrush(T.Muted))
                    e.Graphics.DrawString("输出", f, b, 14, 8);
                using (Pen p = new Pen(T.Border))
                    e.Graphics.DrawLine(p, 0, 29, outHead.Width, 29);
            };

            output = new RichTextBox();
            output.Dock = DockStyle.Fill;
            output.ReadOnly = true;
            output.BorderStyle = BorderStyle.None;
            output.BackColor = T.Panel;
            output.ForeColor = T.Fg;
            output.Font = new Font("Consolas", 10F);
            output.WordWrap = false;
            output.DetectUrls = false;

            Panel outPanel = new Panel();
            outPanel.Dock = DockStyle.Fill;
            outPanel.BackColor = T.Panel;
            outPanel.Controls.Add(output);
            outPanel.Controls.Add(outHead);

            mainSplit = new SplitContainer();
            mainSplit.Dock = DockStyle.Fill;
            mainSplit.Orientation = Orientation.Horizontal;
            mainSplit.SplitterWidth = 4;
            mainSplit.BackColor = T.Border;
            mainSplit.Panel1.Controls.Add(sideSplit);
            mainSplit.Panel2.Controls.Add(outPanel);

            Controls.Add(mainSplit);
        }

        void BuildStatus()
        {
            status = new Panel();
            status.Dock = DockStyle.Bottom;
            status.Height = 26;
            status.BackColor = T.PanelHead;

            lblPos = new Label();
            lblPos.AutoSize = false;
            lblPos.Dock = DockStyle.Left;
            lblPos.Width = 160;
            lblPos.TextAlign = ContentAlignment.MiddleLeft;
            lblPos.Padding = new Padding(12, 0, 0, 0);
            lblPos.ForeColor = T.Muted;
            lblPos.BackColor = T.PanelHead;
            lblPos.Text = "行 1，列 1";

            lblState = new Label();
            lblState.Dock = DockStyle.Right;
            lblState.Width = 260;
            lblState.TextAlign = ContentAlignment.MiddleRight;
            lblState.Padding = new Padding(0, 0, 14, 0);
            lblState.ForeColor = T.Muted;
            lblState.BackColor = T.PanelHead;
            lblState.Text = "就绪";

            status.Controls.Add(lblPos);
            status.Controls.Add(lblState);
            Controls.Add(status);
        }

        void DrawTab(object s, DrawItemEventArgs e)
        {
            Rectangle r = tabs.GetTabRect(e.Index);
            bool sel = tabs.SelectedIndex == e.Index;
            using (SolidBrush b = new SolidBrush(sel ? T.TabActive : T.TabInactive))
                e.Graphics.FillRectangle(b, r);
            using (Pen p = new Pen(T.Border))
                e.Graphics.DrawLine(p, r.Right - 1, r.Top + 6, r.Right - 1, r.Bottom - 6);
            if (sel)
            {
                using (SolidBrush b = new SolidBrush(T.Accent))
                    e.Graphics.FillRectangle(b, r.X, r.Y, r.Width, 2);
            }
            string text = tabs.TabPages[e.Index].Text;
            using (Font f = new Font("Microsoft YaHei UI", 9F))
            using (SolidBrush b = new SolidBrush(sel ? T.FgBright : T.Muted))
                e.Graphics.DrawString(text, f, b, r.X + 12, r.Y + 8);
        }

        // ---------- 文件树 ----------
        void FillTree()
        {
            tree.BeginUpdate();
            tree.Nodes.Clear();
            TreeNode rootNode = new TreeNode(Path.GetFileName(root));
            rootNode.Tag = root;
            rootNode.NodeFont = new Font("Microsoft YaHei UI", 9F, FontStyle.Bold);
            tree.Nodes.Add(rootNode);
            AddDir(rootNode, root, 0);
            rootNode.Expand();
            tree.EndUpdate();
        }

        void AddDir(TreeNode parent, string dir, int depth)
        {
            if (depth > 2) return;
            string[] skip = { "_archive_python", "build", ".git", ".impor-cache", "__pycache__", "node_modules" };
            try
            {
                foreach (string d in Directory.GetDirectories(dir))
                {
                    string name = Path.GetFileName(d);
                    if (Array.IndexOf(skip, name) >= 0) continue;
                    TreeNode n = new TreeNode(name);
                    n.Tag = d;
                    parent.Nodes.Add(n);
                    AddDir(n, d, depth + 1);
                }
                foreach (string f in Directory.GetFiles(dir))
                {
                    string ext = Path.GetExtension(f).ToLowerInvariant();
                    if (ext != ".impor" && ext != ".c" && ext != ".md" && ext != ".txt" && ext != ".toml") continue;
                    TreeNode n = new TreeNode(Path.GetFileName(f));
                    n.Tag = f;
                    parent.Nodes.Add(n);
                }
            }
            catch (Exception) { }
        }

        // ---------- 标签页 ----------
        EditorPane Current()
        {
            if (tabs.SelectedTab == null) return null;
            return tabs.SelectedTab.Controls.Count > 0 ? tabs.SelectedTab.Controls[0] as EditorPane : null;
        }

        void NewTab()
        {
            TabPage page = new TabPage("未命名");
            page.BackColor = T.EditorBg;
            page.Padding = new Padding(0);
            EditorPane pane = new EditorPane(this);
            page.Controls.Add(pane);
            tabs.TabPages.Add(page);
            tabs.SelectedTab = page;
            pane.Box.Focus();
        }

        void CloseTab(TabPage page)
        {
            EditorPane pane = page.Controls.Count > 0 ? page.Controls[0] as EditorPane : null;
            if (pane != null && !pane.ConfirmClose()) return;
            tabs.TabPages.Remove(page);
            if (tabs.TabPages.Count == 0) NewTab();
        }

        void OpenDialog()
        {
            OpenFileDialog d = new OpenFileDialog();
            d.Filter = "Impor 源码 (*.impor)|*.impor|C 源码 (*.c)|*.c|所有文件 (*.*)|*.*";
            d.InitialDirectory = root;
            if (d.ShowDialog(this) == DialogResult.OK) OpenFile(d.FileName);
        }

        void OpenFile(string path)
        {
            foreach (TabPage p in tabs.TabPages)
            {
                EditorPane e = p.Controls.Count > 0 ? p.Controls[0] as EditorPane : null;
                if (e != null && e.Path == path)
                {
                    tabs.SelectedTab = p;
                    return;
                }
            }
            TabPage page = new TabPage(Path.GetFileName(path));
            page.BackColor = T.EditorBg;
            page.Padding = new Padding(0);
            EditorPane pane = new EditorPane(this);
            page.Controls.Add(pane);
            if (!pane.Load(path))
            {
                page.Dispose();
                return;
            }
            tabs.TabPages.Add(page);
            tabs.SelectedTab = page;
            pane.Box.Focus();
        }

        void SaveCurrent(bool asNew)
        {
            EditorPane p = Current();
            if (p != null) p.Save(asNew);
        }

        void CycleFont()
        {
            EditorPane p = Current();
            if (p == null) return;
            float size = p.Box.Font.Size;
            size = size >= 16f ? 10f : size + 1f;
            foreach (TabPage page in tabs.TabPages)
            {
                EditorPane e = page.Controls.Count > 0 ? page.Controls[0] as EditorPane : null;
                if (e != null) e.SetFont(size);
            }
            Toast("字号 " + ((int)size));
        }

        void Toast(string msg)
        {
            lblState.Text = msg;
            lblState.ForeColor = T.Green;
        }

        // ---------- 运行 / 构建 ----------
        void Run()
        {
            EditorPane p = Current();
            if (p == null) return;
            if (!p.SaveIfNeeded()) return;
            if (p.Path.Length == 0 && !p.Save(true)) return;
            Launch("run \"" + p.Path + "\"", "运行");
        }

        void Build()
        {
            EditorPane p = Current();
            if (p == null) return;
            if (!p.SaveIfNeeded()) return;
            if (p.Path.Length == 0 && !p.Save(true)) return;
            string exe = Path.Combine(Path.GetDirectoryName(p.Path),
                Path.GetFileNameWithoutExtension(p.Path) + ".exe");
            Launch("build \"" + p.Path + "\" -o \"" + exe + "\"", "构建");
        }

        void Launch(string args, string label)
        {
            if (running != null)
            {
                Append("\r\n（上一次还在跑，先停止）\r\n");
                return;
            }
            string cli = Path.Combine(root, "impor_native.exe");
            if (!File.Exists(cli))
            {
                MessageBox.Show(this, "找不到 impor_native.exe：\r\n" + cli, "Impor Studio");
                return;
            }
            output.Clear();
            Append("> impor " + args + "\r\n\r\n");

            ProcessStartInfo psi = new ProcessStartInfo(cli);
            psi.Arguments = args;
            psi.WorkingDirectory = root;
            psi.UseShellExecute = false;
            psi.RedirectStandardOutput = true;
            psi.RedirectStandardError = true;
            psi.CreateNoWindow = true;
            psi.StandardOutputEncoding = Utf8;
            psi.StandardErrorEncoding = Utf8;

            Process pr = new Process();
            pr.StartInfo = psi;
            pr.EnableRaisingEvents = true;
            pr.OutputDataReceived += delegate(object s, DataReceivedEventArgs e)
            {
                if (e.Data != null) Post(e.Data + "\r\n", false);
            };
            pr.ErrorDataReceived += delegate(object s, DataReceivedEventArgs e)
            {
                if (e.Data != null) Post(e.Data + "\r\n", true);
            };
            pr.Exited += delegate { OnExit(pr, label); };

            try
            {
                if (!pr.Start()) { Append("[失败] 进程没起来\r\n"); return; }
                running = pr;
                pr.BeginOutputReadLine();
                pr.BeginErrorReadLine();
                watch = Stopwatch.StartNew();
                lblState.Text = label + "中…";
                lblState.ForeColor = T.Orange;
            }
            catch (Exception ex)
            {
                Append("[启动失败] " + ex.Message + "\r\n");
            }
        }

        void Stop()
        {
            if (running == null) return;
            try { running.Kill(); Append("\r\n[已停止]\r\n"); }
            catch (Exception ex) { Append("[停止失败] " + ex.Message + "\r\n"); }
        }

        void OnExit(Process pr, string label)
        {
            int code = -1;
            try { code = pr.ExitCode; } catch (Exception) { }
            double sec = watch != null ? watch.Elapsed.TotalSeconds : 0;
            running = null;
            if (IsDisposed) return;
            try
            {
                BeginInvoke((MethodInvoker)delegate
                {
                    Append("\r\n--- " + label + "结束：退出码 " + code + "，用时 " + sec.ToString("0.00") + " s ---\r\n");
                    lblState.Text = label + " 退出码 " + code + " · " + sec.ToString("0.00") + " s";
                    lblState.ForeColor = code == 0 ? T.Green : T.Red;
                });
            }
            catch (Exception) { }
        }

        void Post(string text, bool isErr)
        {
            if (IsDisposed) return;
            try { BeginInvoke((MethodInvoker)delegate { Append(text); }); }
            catch (Exception) { }
        }

        void Append(string s)
        {
            output.AppendText(s);
            if (output.TextLength > 400000)
                output.Text = output.Text.Substring(output.TextLength - 200000);
            output.SelectionStart = output.TextLength;
            output.ScrollToCaret();
        }

        void About()
        {
            MessageBox.Show(this,
                "Impor Studio\r\n\r\n" +
                "根目录：" + root + "\r\n" +
                "编译器：impor_native.exe（Impor 自举，无 CPython）\r\n" +
                "后端：随包 tcc → x64 原生 exe\r\n\r\n" +
                "F5 运行 / Ctrl+S 保存 / Ctrl+O 打开 / Ctrl+N 新建 / 中键关闭标签",
                "关于 Impor Studio", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }

        void OnClosing(object s, FormClosingEventArgs e)
        {
            if (running != null) { try { running.Kill(); } catch (Exception) { } }
            foreach (TabPage page in tabs.TabPages)
            {
                EditorPane p = page.Controls.Count > 0 ? page.Controls[0] as EditorPane : null;
                if (p != null && !p.ConfirmClose()) { e.Cancel = true; return; }
            }
        }

        // ---------- 无边框窗口的边缘缩放 ----------
        protected override void WndProc(ref Message m)
        {
            const int WM_NCHITTEST = 0x84;
            if (m.Msg == WM_NCHITTEST && WindowState == FormWindowState.Normal)
            {
                base.WndProc(ref m);
                int lp = m.LParam.ToInt32();
                int sx = (short)(lp & 0xFFFF);
                int sy = (short)((lp >> 16) & 0xFFFF);
                Point p = PointToClient(new Point(sx, sy));
                int g = 6;
                bool left = p.X <= g, right = p.X >= ClientSize.Width - g;
                bool top = p.Y <= g, bottom = p.Y >= ClientSize.Height - g;
                if (top && left) m.Result = (IntPtr)13;
                else if (top && right) m.Result = (IntPtr)14;
                else if (bottom && left) m.Result = (IntPtr)16;
                else if (bottom && right) m.Result = (IntPtr)17;
                else if (left) m.Result = (IntPtr)10;
                else if (right) m.Result = (IntPtr)11;
                else if (top) m.Result = (IntPtr)12;
                else if (bottom) m.Result = (IntPtr)15;
                return;
            }
            base.WndProc(ref m);
        }

        // ---------- 键盘 ----------
        protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
        {
            EditorPane p = Current();
            if (keyData == Keys.F5) { Run(); return true; }
            if (keyData == Keys.F6) { Build(); return true; }
            if (keyData == Keys.F7) { Stop(); return true; }
            if (keyData == (Keys.Control | Keys.S)) { SaveCurrent(false); return true; }
            if (keyData == (Keys.Control | Keys.O)) { OpenDialog(); return true; }
            if (keyData == (Keys.Control | Keys.N)) { NewTab(); return true; }
            if (keyData == (Keys.Control | Keys.W))
            {
                if (tabs.SelectedTab != null) CloseTab(tabs.SelectedTab);
                return true;
            }
            if (keyData == (Keys.Control | Keys.Oemplus))
            {
                if (p != null) { float s = Math.Min(18f, p.Box.Font.Size + 1f); p.SetFont(s); }
                return true;
            }
            if (keyData == (Keys.Control | Keys.OemMinus))
            {
                if (p != null) { float s = Math.Max(9f, p.Box.Font.Size - 1f); p.SetFont(s); }
                return true;
            }
            return base.ProcessCmdKey(ref msg, keyData);
        }

        public void UpdatePos(int line, int col)
        {
            lblPos.Text = "行 " + line + "，列 " + col;
        }

        public void SetStatus(string text, Color c)
        {
            lblState.Text = text;
            lblState.ForeColor = c;
        }

        public string Root { get { return root; } }

        static string FindRoot()
        {
            string dir = Path.GetDirectoryName(Application.ExecutablePath);
            for (int i = 0; i < 4 && !string.IsNullOrEmpty(dir); i++)
            {
                if (File.Exists(Path.Combine(dir, "impor_native.exe"))) return dir;
                dir = Path.GetDirectoryName(dir);
            }
            return Path.GetDirectoryName(Application.ExecutablePath);
        }
    }

    // ---------------- 编辑面板 ----------------
    class EditorPane : Panel
    {
        static readonly Encoding Utf8 = new UTF8Encoding(false);

        const string Kw = "def var set if else elif while for in return export import as and or not true false null break continue try catch throw";
        const string Ty = "int str float bool void";
        const string Bi = "print len strcut strfind system fileexists fileread filewrite filelist filemkdir filemv filesize exit to_str exedir args clock arr dict";

        StudioForm owner;
        public RichTextBox Box;
        Panel gutter;
        Timer hlTimer;
        string path = "";
        bool dirty;
        bool loading;
        bool highlighting;

        public string Path { get { return path; } }

        public EditorPane(StudioForm o)
        {
            owner = o;
            Dock = DockStyle.Fill;
            BackColor = T.EditorBg;

            Box = new RichTextBox();
            Box.Dock = DockStyle.Fill;
            Box.Font = new Font("Consolas", 11F);
            Box.BorderStyle = BorderStyle.None;
            Box.BackColor = T.EditorBg;
            Box.ForeColor = T.Fg;
            Box.ScrollBars = RichTextBoxScrollBars.Both;
            Box.WordWrap = false;
            Box.AcceptsTab = true;
            Box.DetectUrls = false;
            Box.HideSelection = false;
            Box.TextChanged += delegate
            {
                if (!loading && !highlighting)
                {
                    dirty = true;
                    UpdateTabText();
                }
                if (!highlighting) { hlTimer.Stop(); hlTimer.Start(); }
            };
            Box.KeyUp += delegate { UpdatePos(); };
            Box.MouseUp += delegate { UpdatePos(); };
            Box.KeyDown += delegate(object s, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Tab)
                {
                    Box.SelectedText = "    ";
                    e.SuppressKeyPress = true;
                }
            };
            Box.VScroll += delegate { gutter.Invalidate(); };
            Box.HScroll += delegate { gutter.Invalidate(); };
            Box.Resize += delegate { gutter.Invalidate(); };

            gutter = new Panel();
            gutter.Dock = DockStyle.Left;
            gutter.Width = 52;
            gutter.BackColor = T.Gutter;
            gutter.Paint += PaintGutter;

            Controls.Add(Box);
            Controls.Add(gutter);

            hlTimer = new Timer();
            hlTimer.Interval = 300;
            hlTimer.Tick += delegate { hlTimer.Stop(); Highlight(); };
        }

        void PaintGutter(object s, PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(T.Gutter);
            using (Pen p = new Pen(T.Border))
                g.DrawLine(p, gutter.Width - 1, 0, gutter.Width - 1, gutter.Height);

            int first = Box.GetLineFromCharIndex(Box.GetCharIndexFromPosition(new Point(2, 2)));
            int last = Box.GetLineFromCharIndex(Box.GetCharIndexFromPosition(new Point(2, Box.Height - 4)));
            int cur = Box.GetLineFromCharIndex(Box.SelectionStart);

            using (Font f = new Font("Consolas", 9.5F))
            using (SolidBrush bn = new SolidBrush(T.MutedDim))
            using (SolidBrush bc = new SolidBrush(T.Accent))
            {
                for (int i = first; i <= last && i < Box.Lines.Length; i++)
                {
                    int idx = Box.GetFirstCharIndexFromLine(i);
                    if (idx < 0) continue;
                    Point pt = Box.GetPositionFromCharIndex(idx);
                    string num = (i + 1).ToString();
                    SizeF sz = g.MeasureString(num, f);
                    g.DrawString(num, f, i == cur ? bc : bn, gutter.Width - 10 - sz.Width, pt.Y);
                }
            }
            // 当前行高亮条
            if (cur >= 0 && cur < Box.Lines.Length)
            {
                int idx = Box.GetFirstCharIndexFromLine(cur);
                if (idx >= 0)
                {
                    Point pt = Box.GetPositionFromCharIndex(idx);
                    using (SolidBrush b = new SolidBrush(Color.FromArgb(60, T.Accent)))
                        g.FillRectangle(b, gutter.Width - 3, pt.Y, 3, Box.Font.Height);
                }
            }
        }

        // ---------- 语法高亮 ----------
        class Span
        {
            public int S, L;
            public Span(int s, int l) { S = s; L = l; }
            public bool Hit(int s, int l) { return s < S + L && S < s + l; }
        }

        void Highlight()
        {
            if (Box.TextLength > 250000) return;
            int selS = Box.SelectionStart;
            int selL = Box.SelectionLength;
            highlighting = true;
            Box.SuspendLayout();
            try
            {
                string text = Box.Text;
                Box.SelectAll();
                Box.SelectionColor = T.Fg;

                List<Span> noGo = new List<Span>();

                foreach (Match m in Regex.Matches(text, "\"[^\"\r\n]*\""))
                {
                    Paint(m.Index, m.Length, T.Green);
                    noGo.Add(new Span(m.Index, m.Length));
                }
                foreach (Match m in Regex.Matches(text, "#[^\r\n]*"))
                {
                    Paint(m.Index, m.Length, T.CommentCol);
                    noGo.Add(new Span(m.Index, m.Length));
                }
                foreach (Match m in Regex.Matches(text, @"\b\d+(\.\d+)?\b"))
                {
                    if (!InSpans(noGo, m.Index, m.Length)) Paint(m.Index, m.Length, T.Orange);
                }
                foreach (Match m in Regex.Matches(text, @"\b(" + Ty.Replace(" ", "|") + @")\b"))
                {
                    if (!InSpans(noGo, m.Index, m.Length)) Paint(m.Index, m.Length, T.Yellow);
                }
                foreach (Match m in Regex.Matches(text, @"\b(" + Kw.Replace(" ", "|") + @")\b"))
                {
                    if (!InSpans(noGo, m.Index, m.Length)) Paint(m.Index, m.Length, T.Purple);
                }
                foreach (Match m in Regex.Matches(text, @"\b(" + Bi.Replace(" ", "|") + @")\b"))
                {
                    if (!InSpans(noGo, m.Index, m.Length)) Paint(m.Index, m.Length, T.Cyan);
                }
            }
            catch (Exception) { }
            finally
            {
                Box.Select(selS, selL);
                Box.ResumeLayout();
                highlighting = false;
            }
        }

        static bool InSpans(List<Span> spans, int s, int l)
        {
            for (int i = 0; i < spans.Count; i++) if (spans[i].Hit(s, l)) return true;
            return false;
        }

        void Paint(int s, int l, Color c)
        {
            Box.Select(s, l);
            Box.SelectionColor = c;
        }

        // ---------- 文件 ----------
        public bool Load(string p)
        {
            try
            {
                string text = File.ReadAllText(p, Utf8);
                text = text.Replace("\r\n", "\n").Replace("\n", "\r\n");
                loading = true;
                Box.Text = text;
                loading = false;
                path = p;
                dirty = false;
                UpdateTabText();
                Box.SelectionStart = 0;
                Box.ScrollToCaret();
                Highlight();
                UpdatePos();
                return true;
            }
            catch (Exception ex)
            {
                loading = false;
                MessageBox.Show("打开失败：" + ex.Message, "Impor Studio");
                return false;
            }
        }

        public bool Save(bool asNew)
        {
            string p = path;
            if (asNew || p.Length == 0)
            {
                SaveFileDialog d = new SaveFileDialog();
                d.Filter = "Impor 源码 (*.impor)|*.impor|所有文件 (*.*)|*.*";
                d.InitialDirectory = owner.Root;
                d.FileName = p.Length > 0 ? System.IO.Path.GetFileName(p) : "未命名.impor";
                if (d.ShowDialog(this) != DialogResult.OK) return false;
                p = d.FileName;
            }
            try
            {
                File.WriteAllText(p, Box.Text.Replace("\r\n", "\n"), Utf8);
                path = p;
                dirty = false;
                UpdateTabText();
                owner.SetStatus("已保存", T.Green);
                return true;
            }
            catch (Exception ex)
            {
                MessageBox.Show("保存失败：" + ex.Message, "Impor Studio");
                return false;
            }
        }

        public bool SaveIfNeeded()
        {
            if (!dirty) return true;
            DialogResult r = MessageBox.Show("文件已修改，要保存吗？", "Impor Studio",
                MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            if (r == DialogResult.Cancel) return false;
            if (r == DialogResult.No) return true;
            return Save(false);
        }

        public bool ConfirmClose()
        {
            return SaveIfNeeded();
        }

        void UpdateTabText()
        {
            if (Parent is TabPage)
            {
                string name = path.Length > 0 ? System.IO.Path.GetFileName(path) : "未命名";
                ((TabPage)Parent).Text = (dirty ? "● " : "") + name;
            }
        }

        void UpdatePos()
        {
            int idx = Box.SelectionStart;
            int line = Box.GetLineFromCharIndex(idx) + 1;
            int first = Box.GetFirstCharIndexFromLine(line - 1);
            if (first < 0) first = 0;
            owner.UpdatePos(line, idx - first + 1);
        }

        public void SetFont(float size)
        {
            Box.Font = new Font("Consolas", size);
            Highlight();
            gutter.Invalidate();
        }
    }
}