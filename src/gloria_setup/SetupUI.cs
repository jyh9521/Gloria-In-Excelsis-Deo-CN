// Custom-drawn Material 3 Expressive UI for GloriaSetup (WinForms + GDI+ only, no dependencies).
// Everything is laid out in device independent pixels (720 x 684) and scaled by the monitor DPI.
// Motion uses critically/under-damped springs like M3 Expressive's motion physics.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Text;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

namespace GloriaSetup
{
    // ------------------------------------------------------------------------
    // Theme (M3 dark scheme generated around the logo's amber glow)
    // ------------------------------------------------------------------------
    static class T
    {
        public static readonly Color Surface = Hex(0x17130E), SurfaceLow = Hex(0x201B16), SurfaceC = Hex(0x251F1A),
            SurfaceHigh = Hex(0x2F2924), SurfaceHighest = Hex(0x3A3430),
            Primary = Hex(0xFFB868), OnPrimary = Hex(0x482900), PrimaryContainer = Hex(0x6A3F00), OnPrimaryContainer = Hex(0xFFDCBC),
            SecondaryContainer = Hex(0x56432F), OnSecondaryContainer = Hex(0xFBDEC1),
            Tertiary = Hex(0xFFB1C3), TertiaryContainer = Hex(0x6F3747), OnTertiaryContainer = Hex(0xFFD9E0),
            OnSurface = Hex(0xEDE0D6), OnSurfaceVariant = Hex(0xD6C4B4), Outline = Hex(0x9F8E80), OutlineVariant = Hex(0x52443A),
            Error = Hex(0xFFB4AB);

        static Color Hex(int v) { return Color.FromArgb(255, (v >> 16) & 255, (v >> 8) & 255, v & 255); }
        public static Color A(Color c, double a) { return Color.FromArgb((int)Math.Max(0, Math.Min(255, c.A * a)), c.R, c.G, c.B); }
        public static Color Mix(Color a, Color b, double t)
        {
            t = Math.Max(0, Math.Min(1, t));
            return Color.FromArgb((int)(a.A + (b.A - a.A) * t), (int)(a.R + (b.R - a.R) * t), (int)(a.G + (b.G - a.G) * t), (int)(a.B + (b.B - a.B) * t));
        }

        static string family;
        public static string Family
        {
            get
            {
                if (family != null) return family;
                var installed = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                using (var fc = new InstalledFontCollection()) foreach (FontFamily f in fc.Families) installed.Add(f.Name);
                foreach (string n in new[] { "Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Segoe UI" })
                    if (installed.Contains(n)) { family = n; return family; }
                family = FontFamily.GenericSansSerif.Name;
                return family;
            }
        }
        static readonly Dictionary<string, Font> fonts = new Dictionary<string, Font>();
        public static Font F(float px, bool bold = false)
        {
            string k = px + (bold ? "b" : "");
            Font f;
            if (!fonts.TryGetValue(k, out f)) { f = new Font(Family, px, bold ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Pixel); fonts[k] = f; }
            return f;
        }
    }

    // ------------------------------------------------------------------------
    // Spring motion
    // ------------------------------------------------------------------------
    class Spring
    {
        public static readonly List<Spring> All = new List<Spring>();
        public double Value, Target, Velocity, Stiffness, Damping;
        public Spring(double v = 0, double stiffness = 700, double dampingRatio = 1.0)
        {
            Value = Target = v; Stiffness = stiffness; Damping = 2 * dampingRatio * Math.Sqrt(stiffness);
            All.Add(this);
        }
        public float F { get { return (float)Value; } }
        public void Snap(double v) { Value = Target = v; Velocity = 0; }
        public bool Step(double dt)
        {
            if (Math.Abs(Value - Target) < 0.0005 && Math.Abs(Velocity) < 0.001) { Value = Target; Velocity = 0; return false; }
            int n = (int)Math.Ceiling(dt / 0.004);
            double h = dt / n;
            for (int i = 0; i < n; i++)
            {
                double a = -Stiffness * (Value - Target) - Damping * Velocity;
                Velocity += a * h; Value += Velocity * h;
            }
            return true;
        }
    }

    // ------------------------------------------------------------------------
    // Drawing helpers
    // ------------------------------------------------------------------------
    static class G
    {
        public static GraphicsPath Round(RectangleF r, float tl, float tr, float br, float bl)
        {
            var p = new GraphicsPath();
            float m = Math.Min(r.Width, r.Height) / 2;
            tl = Math.Min(tl, m); tr = Math.Min(tr, m); br = Math.Min(br, m); bl = Math.Min(bl, m);
            if (tl > 0) p.AddArc(r.X, r.Y, tl * 2, tl * 2, 180, 90); else p.AddLine(r.X, r.Y, r.X, r.Y);
            if (tr > 0) p.AddArc(r.Right - tr * 2, r.Y, tr * 2, tr * 2, 270, 90); else p.AddLine(r.Right, r.Y, r.Right, r.Y);
            if (br > 0) p.AddArc(r.Right - br * 2, r.Bottom - br * 2, br * 2, br * 2, 0, 90); else p.AddLine(r.Right, r.Bottom, r.Right, r.Bottom);
            if (bl > 0) p.AddArc(r.X, r.Bottom - bl * 2, bl * 2, bl * 2, 90, 90); else p.AddLine(r.X, r.Bottom, r.X, r.Bottom);
            p.CloseFigure();
            return p;
        }
        public static GraphicsPath Round(RectangleF r, float rad) { return Round(r, rad, rad, rad, rad); }

        public static void Fill(Graphics g, GraphicsPath p, Color c) { using (var b = new SolidBrush(c)) g.FillPath(b, p); p.Dispose(); }

        // M3 Expressive shape: n-lobed "cookie"/scallop
        public static GraphicsPath Cookie(PointF c, float radius, int lobes, float depth, float rotDeg)
        {
            var pts = new PointF[180];
            double rot = rotDeg * Math.PI / 180;
            for (int i = 0; i < pts.Length; i++)
            {
                double a = i * 2 * Math.PI / pts.Length;
                double r = radius * (1 - depth + depth * Math.Cos(lobes * a));
                pts[i] = new PointF(c.X + (float)(r * Math.Cos(a + rot)), c.Y + (float)(r * Math.Sin(a + rot)));
            }
            var p = new GraphicsPath();
            p.AddClosedCurve(pts, 0.5f);
            return p;
        }

        public static void Text(Graphics g, string s, Font f, Color c, RectangleF r, StringAlignment h = StringAlignment.Near,
            StringAlignment v = StringAlignment.Center, StringTrimming trim = StringTrimming.EllipsisCharacter, bool wrap = false)
        {
            using (var sf = new StringFormat())
            using (var b = new SolidBrush(c))
            {
                sf.Alignment = h; sf.LineAlignment = v; sf.Trimming = trim;
                if (!wrap) sf.FormatFlags = StringFormatFlags.NoWrap;
                g.DrawString(s, f, b, r, sf);
            }
        }
        public static float Measure(Graphics g, string s, Font f)
        {
            using (var sf = new StringFormat(StringFormat.GenericTypographic)) { sf.FormatFlags |= StringFormatFlags.MeasureTrailingSpaces; return g.MeasureString(s, f, 2000, sf).Width; }
        }
        public static Pen P(Color c, float w) { var p = new Pen(c, w); p.StartCap = p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round; return p; }
    }

    // ------------------------------------------------------------------------
    // Widgets
    // ------------------------------------------------------------------------
    abstract class Widget
    {
        public RectangleF B;
        public bool Enabled = true;
        public Action Click;
        public readonly Spring Hover = new Spring(0, 900, 1), Press = new Spring(0, 900, 0.75);
        public virtual bool Hit(PointF p) { return B.Contains(p); }
        public abstract void Paint(Graphics g, float a);
        protected void State(Graphics g, GraphicsPath path, Color on, float a)
        {
            double o = Math.Max(Hover.Value * 0.08, Press.Value * 0.12);
            if (o > 0.002 && Enabled) G.Fill(g, path, T.A(on, o * a)); else path.Dispose();
        }
    }

    enum BtnKind { Filled, Tonal, Text }

    class Button : Widget
    {
        public string Label; public BtnKind Kind; public float FontPx = 14;
        public Button(string label, BtnKind kind) { Label = label; Kind = kind; }
        public override void Paint(Graphics g, float a)
        {
            // M3E: pressing morphs the pill into a rounded square and squashes slightly
            float rad = B.Height / 2 * (1 - 0.45f * Press.F);
            float sx = 1 - 0.03f * Press.F;
            RectangleF r = new RectangleF(B.X + B.Width * (1 - sx) / 2, B.Y + B.Height * (1 - sx) / 2, B.Width * sx, B.Height * sx);
            Color bg, fg;
            if (!Enabled) { bg = Kind == BtnKind.Text ? Color.Transparent : T.A(T.OnSurface, 0.12); fg = T.A(T.OnSurface, 0.38); }
            else if (Kind == BtnKind.Filled) { bg = T.Primary; fg = T.OnPrimary; }
            else if (Kind == BtnKind.Tonal) { bg = T.SecondaryContainer; fg = T.OnSecondaryContainer; }
            else { bg = Color.Transparent; fg = T.Primary; }
            if (bg.A > 0) G.Fill(g, G.Round(r, rad), T.A(bg, a));
            State(g, G.Round(r, rad), fg, a);
            G.Text(g, Label, T.F(FontPx, true), T.A(fg, a), r, StringAlignment.Center);
        }
    }

    class IconButton : Widget
    {
        public string Icon;
        public IconButton(string icon) { Icon = icon; }
        public override void Paint(Graphics g, float a)
        {
            var c = new PointF(B.X + B.Width / 2, B.Y + B.Height / 2);
            float s = B.Width / 2 * (1 - 0.1f * Press.F);
            State(g, G.Cookie(c, s, 1, 0, 0), T.OnSurfaceVariant, a);
            using (var p = G.P(T.A(T.OnSurfaceVariant, a), 1.6f))
            {
                if (Icon == "close") { g.DrawLine(p, c.X - 5, c.Y - 5, c.X + 5, c.Y + 5); g.DrawLine(p, c.X + 5, c.Y - 5, c.X - 5, c.Y + 5); }
                else g.DrawLine(p, c.X - 6, c.Y, c.X + 6, c.Y);
            }
        }
    }

    class Link : Widget
    {
        public string Label;
        public Link(string l) { Label = l; }
        public override void Paint(Graphics g, float a)
        {
            Font f = T.F(13, true);
            Color c = T.Mix(T.OnSurfaceVariant, T.Primary, Hover.Value);
            G.Text(g, Label, f, T.A(c, a), B, StringAlignment.Far);
            float w = G.Measure(g, Label, f);
            float x1 = B.Right - 1, x0 = x1 - w * Hover.F;
            if (Hover.Value > 0.01) using (var p = G.P(T.A(T.Primary, a), 1.2f)) g.DrawLine(p, x0, B.Bottom - 3, x1, B.Bottom - 3);
        }
    }

    class Switch : Widget
    {
        public bool On = true; public string Label;
        public readonly Spring Pos = new Spring(1, 520, 0.68);
        public Switch(string label) { Label = label; Click = delegate { On = !On; Pos.Target = On ? 1 : 0; }; }
        public override void Paint(Graphics g, float a)
        {
            var track = new RectangleF(B.X, B.Y + (B.Height - 32) / 2, 52, 32);
            float t = Pos.F;
            G.Fill(g, G.Round(track, 16), T.A(T.Mix(T.SurfaceHighest, T.Primary, t), a));
            if (t < 0.99) using (var p = new Pen(T.A(T.Outline, a * (1 - t)), 2)) using (var path = G.Round(RectangleF.Inflate(track, -1, -1), 15)) g.DrawPath(p, path);
            float d = 16 + 8 * t + 4 * Press.F;
            var c = new PointF(track.X + 16 + 20 * t, track.Y + 16);
            State(g, G.Cookie(c, 20, 1, 0, 0), t > 0.5 ? T.Primary : T.OnSurfaceVariant, a);
            G.Fill(g, G.Cookie(c, d / 2, 1, 0, 0), T.A(T.Mix(T.Outline, T.OnPrimary, t), a));
            if (t > 0.5) using (var p = G.P(T.A(T.Primary, a * (t - 0.5f) * 2), 2f))
                g.DrawLines(p, new[] { new PointF(c.X - 4.5f, c.Y), new PointF(c.X - 1.2f, c.Y + 3.3f), new PointF(c.X + 4.8f, c.Y - 3.5f) });
            G.Text(g, Label, T.F(14), T.A(T.OnSurface, a), new RectangleF(track.Right + 14, B.Y, B.Right - track.Right - 14, B.Height));
        }
    }

    // A row in a segmented M3 list: leading expressive shape, title, subtitle, trailing action
    class SourceRow : Widget
    {
        public string Title, Value, Placeholder, Badge, Action = "更换", Icon = "disc";
        public bool Required, Ok;
        public float Tl = 20, Tr = 20, Br = 20, Bl = 20;
        public readonly Spring Pop = new Spring(1, 420, 0.55);
        public override void Paint(Graphics g, float a)
        {
            G.Fill(g, G.Round(B, Tl, Tr, Br, Bl), T.A(T.SurfaceC, a));
            State(g, G.Round(B, Tl, Tr, Br, Bl), T.OnSurface, a);
            var c = new PointF(B.X + 38, B.Y + B.Height / 2);
            float rot = (float)(Hover.Value * 25);
            Color shape = Ok ? T.PrimaryContainer : (Required ? T.TertiaryContainer : T.SurfaceHighest);
            Color onShape = Ok ? T.OnPrimaryContainer : (Required ? T.OnTertiaryContainer : T.OnSurfaceVariant);
            G.Fill(g, G.Cookie(c, 20 * (0.85f + 0.15f * Pop.F), 8, 0.07f, rot), T.A(shape, a));
            if (Icon == "folder")
            {
                using (var p = G.P(T.A(onShape, a), 1.8f))
                {
                    g.DrawLines(p, new[] { new PointF(c.X - 8, c.Y + 6), new PointF(c.X - 8, c.Y - 6), new PointF(c.X - 3, c.Y - 6), new PointF(c.X - 1, c.Y - 3.5f),
                        new PointF(c.X + 8, c.Y - 3.5f), new PointF(c.X + 8, c.Y + 6), new PointF(c.X - 8, c.Y + 6) });
                }
            }
            else G.Text(g, Badge, T.F(16, true), T.A(onShape, a), new RectangleF(c.X - 20, c.Y - 20, 40, 40), StringAlignment.Center);

            float tx = B.X + 72, aw = 88;
            G.Text(g, Title, T.F(15, true), T.A(T.OnSurface, a), new RectangleF(tx, B.Y + 11, B.Width - tx + B.X - aw - 16, 22));
            bool empty = string.IsNullOrEmpty(Value);
            Color sc = empty ? (Required ? T.Error : T.OnSurfaceVariant) : T.OnSurfaceVariant;
            G.Text(g, empty ? Placeholder : Value, T.F(12.5f), T.A(sc, a), new RectangleF(tx, B.Y + 33, B.Width - tx + B.X - aw - 16, 20),
                StringAlignment.Near, StringAlignment.Center, StringTrimming.EllipsisPath);
            var btn = new RectangleF(B.Right - aw - 12, B.Y + (B.Height - 36) / 2, aw, 36);
            G.Fill(g, G.Round(btn, 18), T.A(T.SecondaryContainer, a));
            G.Text(g, Action, T.F(13, true), T.A(T.OnSecondaryContainer, a), btn, StringAlignment.Center);
        }
    }

    // ------------------------------------------------------------------------
    // Main window
    // ------------------------------------------------------------------------
    class MainForm : Form
    {
        const float W = 720, H = 684;
        float scale = 1;
        readonly string patchDir = AppDomain.CurrentDomain.BaseDirectory;
        Image logo;
        readonly System.Windows.Forms.Timer timer = new System.Windows.Forms.Timer();
        readonly Stopwatch clock = Stopwatch.StartNew();
        double lastT, time;

        // pages: 0 = sources, 1 = installing, 2 = done
        int page, prevPage = -1;
        readonly Spring pageT = new Spring(1, 260, 1.0);
        readonly Dictionary<int, List<Widget>> widgets = new Dictionary<int, List<Widget>>();
        readonly List<Widget> chrome = new List<Widget>();

        readonly SourceRow[] cd = new SourceRow[3];
        SourceRow targetRow;
        Switch shortcutSw;
        Button installBtn, launchBtn, doneBtn;
        Link credit;

        // install progress
        string stageTitle = "准备中", stageDetail = "";
        readonly Spring progress = new Spring(0, 120, 1.0);
        readonly List<string> logLines = new List<string>();
        string installedTo;
        bool installing;

        // overlay (dialog or menu)
        class Overlay
        {
            public bool IsMenu; public string Title, Body; public RectangleF Anchor;
            public List<Button> Buttons = new List<Button>();
            public List<KeyValuePair<string, Action>> Items = new List<KeyValuePair<string, Action>>();
            public Spring Show = new Spring(0, 500, 0.8);
            public bool Closing; public int HoverItem = -1;
        }
        Overlay overlay;

        Widget hot, pressed;
        bool dragging;

        public MainForm()
        {
            Text = "她的骑士团 简体中文版安装器";
            FormBorderStyle = FormBorderStyle.None;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = T.Surface;
            DoubleBuffered = true;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            using (Graphics g = CreateGraphics()) scale = g.DpiX / 96f;
            ClientSize = new Size((int)(W * scale), (int)(H * scale));
            try
            {
                Stream s = Assembly.GetExecutingAssembly().GetManifestResourceStream("logo.png");
                if (s != null) logo = Image.FromStream(s);
            }
            catch { }
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }

            BuildWidgets();
            AutoDetect();
            RefreshRows();

            timer.Interval = 15;
            timer.Tick += delegate { Tick(); };
            timer.Start();
        }

        protected override CreateParams CreateParams
        {
            get { CreateParams cp = base.CreateParams; cp.ClassStyle |= 0x20000; /* CS_DROPSHADOW */ return cp; }
        }

        [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr h, int attr, ref int v, int size);
        [DllImport("user32.dll")] static extern bool ReleaseCapture();
        [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr h, int msg, IntPtr w, IntPtr l);

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            try { int v = 2; DwmSetWindowAttribute(Handle, 33, ref v, 4); /* rounded corners on Windows 11 */ } catch { }
            try { int v = 1; DwmSetWindowAttribute(Handle, 20, ref v, 4); } catch { }
        }

        void BuildWidgets()
        {
            var close = new IconButton("close"); close.B = new RectangleF(W - 52, 10, 40, 40); close.Click = TryClose;
            var min = new IconButton("min"); min.B = new RectangleF(W - 96, 10, 40, 40); min.Click = delegate { WindowState = FormWindowState.Minimized; };
            credit = new Link("伯翎飞云"); credit.B = new RectangleF(W - 160, H - 40, 128, 24);
            credit.Click = delegate { try { Process.Start("https://blog.blfy.cc/"); } catch { } };
            chrome.AddRange(new Widget[] { close, min, credit });

            var p0 = new List<Widget>();
            string[] titles = { "CD1  ·  语音与音效", "CD2  ·  游戏本体", "CD3  ·  背景音乐" };
            for (int i = 0; i < 3; i++)
            {
                var r = new SourceRow();
                r.Title = titles[i]; r.Badge = (i + 1).ToString(); r.Required = i < 2;
                r.Placeholder = i < 2 ? "未选择：请选择镜像文件或光驱" : "可选：不选择则游戏没有背景音乐";
                r.B = new RectangleF(32, 236 + i * 70, W - 64, 66);
                r.Tl = r.Tr = i == 0 ? 24 : 6; r.Bl = r.Br = i == 2 ? 24 : 6;
                int idx = i;
                r.Click = delegate { OpenSourceMenu(idx); };
                cd[i] = r; p0.Add(r);
            }
            targetRow = new SourceRow();
            targetRow.Title = "安装位置"; targetRow.Icon = "folder"; targetRow.Action = "更改"; targetRow.Ok = true;
            targetRow.Value = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86), "hergloria");
            targetRow.B = new RectangleF(32, 490, W - 64, 66); targetRow.Tl = targetRow.Tr = targetRow.Bl = targetRow.Br = 24;
            targetRow.Click = BrowseTarget;
            p0.Add(targetRow);
            shortcutSw = new Switch("创建桌面快捷方式"); shortcutSw.B = new RectangleF(36, 584, 260, 44);
            p0.Add(shortcutSw);
            installBtn = new Button("开始安装", BtnKind.Filled); installBtn.FontPx = 15;
            installBtn.B = new RectangleF(W - 32 - 168, 580, 168, 52); installBtn.Click = StartInstall;
            p0.Add(installBtn);
            widgets[0] = p0;

            widgets[1] = new List<Widget>();

            launchBtn = new Button("启动游戏", BtnKind.Filled); launchBtn.FontPx = 15;
            launchBtn.B = new RectangleF(W / 2 - 176, 566, 168, 52);
            launchBtn.Click = delegate
            {
                try { var psi = new ProcessStartInfo(Path.Combine(installedTo, "hergloria.exe")); psi.WorkingDirectory = installedTo; Process.Start(psi); } catch { }
                Close();
            };
            doneBtn = new Button("完成", BtnKind.Tonal); doneBtn.FontPx = 15;
            doneBtn.B = new RectangleF(W / 2 + 8, 566, 168, 52); doneBtn.Click = Close;
            widgets[2] = new List<Widget> { launchBtn, doneBtn };
        }

        // ------------------------------------------------------------------ sources
        void AutoDetect()
        {
            try
            {
                foreach (DriveInfo d in DriveInfo.GetDrives())
                {
                    if (d.DriveType != DriveType.CDRom || !d.IsReady) continue;
                    string root = d.RootDirectory.FullName;
                    int i = DriveKind(root);
                    if (i >= 0 && string.IsNullOrEmpty(cd[i].Value)) cd[i].Value = root.Substring(0, 2);
                }
            }
            catch { }
            var dirs = new List<string> { patchDir, Path.Combine(patchDir, ".."), Path.Combine(patchDir, "..", "Original Game Files"), Path.Combine(patchDir, "..", "..", "Original Game Files") };
            foreach (string dir in dirs)
            {
                try
                {
                    if (!Directory.Exists(dir)) continue;
                    foreach (string ext in new[] { "*.mds", "*.cue", "*.iso", "*.mdf" })
                        foreach (string f in Directory.GetFiles(dir, ext))
                        {
                            string n = Path.GetFileNameWithoutExtension(f).ToUpperInvariant().Replace(" ", "");
                            for (int i = 0; i < 3; i++)
                                if ((n.EndsWith("CD" + (i + 1)) || n.Contains("CD" + (i + 1) + "_") || n.Contains("DISC" + (i + 1))) && string.IsNullOrEmpty(cd[i].Value))
                                    cd[i].Value = Path.GetFullPath(f);
                        }
                }
                catch { }
            }
        }

        static int DriveKind(string root)
        {
            try
            {
                if (Directory.GetFiles(root, "SETUP_G*.EXE").Length > 0) return 0;
                if (Directory.GetFiles(root, "SETUP_C*.EXE").Length > 0) return 1;
                if (Directory.GetFiles(root, "*.cda").Length >= 20) return 2;
            }
            catch { }
            return -1;
        }

        void RefreshRows()
        {
            for (int i = 0; i < 3; i++)
            {
                bool ok = !string.IsNullOrEmpty(cd[i].Value);
                if (ok != cd[i].Ok) { cd[i].Pop.Value = 0.4; cd[i].Pop.Target = 1; }
                cd[i].Ok = ok;
                cd[i].Action = ok ? "更换" : "选择";
            }
            installBtn.Enabled = cd[0].Ok && cd[1].Ok;
            Invalidate();
        }

        void OpenSourceMenu(int idx)
        {
            var o = new Overlay(); o.IsMenu = true; o.Anchor = cd[idx].B;
            o.Items.Add(new KeyValuePair<string, Action>("选择镜像文件…", delegate { BrowseImage(idx); }));
            try
            {
                foreach (DriveInfo d in DriveInfo.GetDrives())
                {
                    if (d.DriveType != DriveType.CDRom) continue;
                    string letter = d.Name.Substring(0, 2);
                    string label = "光驱 " + letter;
                    try { if (d.IsReady && d.VolumeLabel.Length > 0) label += "（" + d.VolumeLabel + "）"; else if (!d.IsReady) label += "（无光盘）"; } catch { }
                    o.Items.Add(new KeyValuePair<string, Action>(label, delegate { cd[idx].Value = letter; RefreshRows(); }));
                }
            }
            catch { }
            if (!string.IsNullOrEmpty(cd[idx].Value))
                o.Items.Add(new KeyValuePair<string, Action>("清除", delegate { cd[idx].Value = null; RefreshRows(); }));
            ShowOverlay(o);
        }

        void BrowseImage(int idx)
        {
            using (var d = new OpenFileDialog())
            {
                d.Filter = "光盘镜像 (*.mds;*.mdf;*.iso;*.cue;*.bin;*.img)|*.mds;*.mdf;*.iso;*.cue;*.bin;*.img|所有文件 (*.*)|*.*";
                d.Title = "选择 CD" + (idx + 1) + " 镜像";
                if (d.ShowDialog(this) == DialogResult.OK) { cd[idx].Value = d.FileName; RefreshRows(); }
            }
        }

        void BrowseTarget()
        {
            using (var d = new FolderBrowserDialog())
            {
                d.Description = "选择游戏安装位置（会在其中直接放置游戏文件）";
                d.SelectedPath = targetRow.Value;
                if (d.ShowDialog(this) == DialogResult.OK) { targetRow.Value = d.SelectedPath; targetRow.Pop.Value = 0.4; targetRow.Pop.Target = 1; Invalidate(); }
            }
        }

        // ------------------------------------------------------------------ overlays
        void ShowOverlay(Overlay o) { overlay = o; o.Show.Target = 1; hot = null; Invalidate(); }
        void CloseOverlay() { if (overlay != null) { overlay.Closing = true; overlay.Show.Target = 0; } }

        void Dialog(string title, string body, string ok, string cancel, Action<bool> done)
        {
            var o = new Overlay(); o.Title = title; o.Body = body;
            if (cancel != null)
            {
                var c = new Button(cancel, BtnKind.Text); c.Click = delegate { CloseOverlay(); if (done != null) done(false); };
                o.Buttons.Add(c);
            }
            var b = new Button(ok, BtnKind.Text); b.Click = delegate { CloseOverlay(); if (done != null) done(true); };
            o.Buttons.Add(b);
            ShowOverlay(o);
        }

        RectangleF DialogRect(Graphics g, Overlay o)
        {
            float w = 380;
            float bodyH = 0;
            using (var sf = new StringFormat()) bodyH = g.MeasureString(o.Body, T.F(14), (int)(w - 48), sf).Height;
            float h = 24 + 32 + 16 + bodyH + 24 + 40 + 20;
            return new RectangleF((W - w) / 2, (H - h) / 2, w, h);
        }

        RectangleF MenuRect(Overlay o)
        {
            float h = 8 + o.Items.Count * 48 + 8;
            float y = o.Anchor.Bottom + 4;
            if (y + h > H - 12) y = o.Anchor.Y - 4 - h;
            return new RectangleF(o.Anchor.Right - 12 - 280, y, 280, h);
        }

        // ------------------------------------------------------------------ install
        void StartInstall()
        {
            if (!cd[0].Ok || !cd[1].Ok) return;
            if (!cd[2].Ok)
            {
                Dialog("没有选择 CD3", "不选择 CD3 的话，游戏将没有背景音乐。以后也可以重新运行安装程序补上。", "继续安装", "返回", delegate (bool yes) { if (yes) RunInstall(); });
                return;
            }
            RunInstall();
        }

        void RunInstall()
        {
            GoTo(1);
            installing = true;
            progress.Snap(0);
            logLines.Clear();
            string c1 = cd[0].Value, c2 = cd[1].Value, c3 = cd[2].Value, target = targetRow.Value.Trim();
            bool sc = shortcutSw.On;
            var th = new Thread(delegate ()
            {
                string error = null, scError = null; bool cancelled = false;
                var inst = new Installer();
                try
                {
                    inst.Log = s => Ui(delegate { logLines.Add(s.Trim()); if (logLines.Count > 200) logLines.RemoveAt(0); });
                    inst.Stage = s => Ui(delegate { stageTitle = s; });
                    inst.Progress = (s, v) => Ui(delegate { stageDetail = s; progress.Target = v; });
                    inst.Confirm = AskFromWorker;
                    inst.Run(c1, c2, c3, target, sc);
                    scError = inst.ShortcutError;
                }
                catch (OperationCanceledException) { cancelled = true; }
                catch (UnauthorizedAccessException ex) { error = "没有写入权限：" + ex.Message; }
                catch (Exception ex) { error = ex.Message; }
                Ui(delegate
                {
                    installing = false;
                    if (error == null && !cancelled)
                    {
                        installedTo = target; progress.Target = 1; GoTo(2);
                        if (scError != null) Dialog("快捷方式没有创建成功", "游戏已经装好，可以直接运行 " + Path.Combine(target, "hergloria.exe") + "。\n原因：" + scError, "好", null, null);
                    }
                    else
                    {
                        GoTo(0);
                        if (error != null) Dialog("安装没有完成", error, "好", null, null);
                    }
                });
            });
            th.IsBackground = true;
            th.Start();
        }

        void Ui(Action a) { try { BeginInvoke(a); } catch { } }

        bool AskFromWorker(string msg)
        {
            var ev = new ManualResetEvent(false);
            bool answer = false;
            Ui(delegate { Dialog("请确认", msg, "继续", "取消", delegate (bool yes) { answer = yes; ev.Set(); }); });
            ev.WaitOne();
            return answer;
        }

        // Alt+F4 / "Close window" on the taskbar bypass the close button: ask the same question
        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (installing && e.CloseReason == CloseReason.UserClosing)
            {
                e.Cancel = true;
                if (overlay == null) TryClose();   // never replace an open question the installer is waiting on
            }
            base.OnFormClosing(e);
        }

        void TryClose()
        {
            if (installing)
                Dialog("安装尚未完成", "现在退出会留下不完整的游戏文件，之后需要重新安装。确定要退出吗？", "退出", "继续安装", delegate (bool yes) { if (yes) Environment.Exit(1); });
            else Close();
        }

        void GoTo(int p) { if (p == page) return; prevPage = page; page = p; pageT.Snap(0); pageT.Target = 1; hot = null; Invalidate(); }

        // ------------------------------------------------------------------ loop
        void Tick()
        {
            double now = clock.Elapsed.TotalSeconds;
            double dt = Math.Min(0.05, now - lastT); lastT = now; time += dt;
            foreach (Spring s in Spring.All) s.Step(dt);
            if (overlay != null && overlay.Closing && overlay.Show.Value < 0.02) overlay = null;
            Invalidate(); // hero shapes, wavy progress and the done badge are always moving
        }

        // ------------------------------------------------------------------ input
        PointF Dip(Point p) { return new PointF(p.X / scale, p.Y / scale); }

        IEnumerable<Widget> Active()
        {
            if (overlay != null)
            {
                foreach (Button b in overlay.Buttons) yield return b;
                yield break;
            }
            foreach (Widget w in chrome) yield return w;
            if (pageT.Value > 0.6) foreach (Widget w in widgets[page]) yield return w;
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            PointF p = Dip(e.Location);
            if (overlay != null && overlay.IsMenu)
            {
                RectangleF m = MenuRect(overlay);
                overlay.HoverItem = m.Contains(p) ? (int)((p.Y - m.Y - 8) / 48) : -1;
            }
            Widget h = null;
            foreach (Widget w in Active()) if (w.Enabled && w.Hit(p)) h = w;
            if (h != hot)
            {
                if (hot != null) hot.Hover.Target = 0;
                hot = h;
                if (hot != null) hot.Hover.Target = 1;
            }
            Cursor = (h != null || (overlay != null && overlay.IsMenu && overlay.HoverItem >= 0)) ? Cursors.Hand : Cursors.Default;
        }

        protected override void OnMouseLeave(EventArgs e) { if (hot != null) hot.Hover.Target = 0; hot = null; }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left) return;
            PointF p = Dip(e.Location);
            if (overlay != null)
            {
                if (overlay.IsMenu)
                {
                    RectangleF m = MenuRect(overlay);
                    if (m.Contains(p))
                    {
                        int i = (int)((p.Y - m.Y - 8) / 48);
                        if (i >= 0 && i < overlay.Items.Count) { Action act = overlay.Items[i].Value; CloseOverlay(); BeginInvoke(act); }
                    }
                    else CloseOverlay();
                    return;
                }
            }
            if (hot != null && hot.Hit(p)) { pressed = hot; pressed.Press.Target = 1; Capture = true; return; }
            if (overlay == null)
            {
                dragging = true;
                ReleaseCapture();
                SendMessage(Handle, 0xA1, (IntPtr)2, IntPtr.Zero); // WM_NCLBUTTONDOWN, HTCAPTION
                dragging = false;
            }
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            if (pressed == null) return;
            Widget w = pressed; pressed = null; Capture = false;
            w.Press.Target = 0;
            if (w.Hit(Dip(e.Location)) && w.Enabled && w.Click != null) w.Click();
        }

        // ------------------------------------------------------------------ paint
        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.ScaleTransform(scale, scale);
            Render(g);
        }

        public void Render(Graphics g)
        {
            g.Clear(T.Surface);
            PaintHero(g);
            float t = pageT.F;
            if (prevPage >= 0 && t < 1) PaintPage(g, prevPage, -48 * t, Math.Max(0, 1 - t * 1.6f));
            PaintPage(g, page, 48 * (1 - t), Math.Min(1, t * 1.3f));
            foreach (Widget w in chrome) w.Paint(g, 1);
            G.Text(g, "v4.0.3 韩文版  ·  简体中文汉化  ·  免 CD  ·  Windows 10/11", T.F(12), T.A(T.OnSurfaceVariant, 0.7), new RectangleF(32, H - 40, 440, 24));
            if (overlay != null) PaintOverlay(g, overlay);
        }

        void PaintHero(Graphics g)
        {
            var heroC = new PointF(W / 2, 110);
            // warm glow
            using (var gp = new GraphicsPath())
            {
                gp.AddEllipse(heroC.X - 340, heroC.Y - 150, 680, 300);
                using (var b = new PathGradientBrush(gp))
                {
                    b.CenterColor = T.A(T.PrimaryContainer, 0.55);
                    b.SurroundColors = new[] { T.A(T.Surface, 0) };
                    g.FillPath(b, gp);
                }
            }
            // slowly morphing M3E shapes behind the logo
            float sp = (float)time;
            G.Fill(g, G.Cookie(new PointF(heroC.X - 250, heroC.Y - 10), 70, 9, 0.06f + 0.02f * (float)Math.Sin(sp * 0.8), sp * 8), T.A(T.Primary, 0.06));
            G.Fill(g, G.Cookie(new PointF(heroC.X + 262, heroC.Y + 24), 52, 6, 0.10f, -sp * 11), T.A(T.Tertiary, 0.05));
            G.Fill(g, G.Cookie(new PointF(heroC.X + 205, heroC.Y - 62), 18, 4, 0.18f, sp * 30), T.A(T.Primary, 0.12));
            if (logo != null)
            {
                float lw = 430, lh = lw * logo.Height / logo.Width;
                g.DrawImage(logo, heroC.X - lw / 2, heroC.Y - lh / 2 - 8, lw, lh);
            }
            else G.Text(g, "她的骑士团", T.F(48, true), T.Primary, new RectangleF(0, 50, W, 100), StringAlignment.Center);
            G.Text(g, "简体中文版安装器", T.F(14, true), T.Primary, new RectangleF(0, 172, W, 24), StringAlignment.Center);
        }

        void PaintPage(Graphics g, int p, float dx, float a)
        {
            if (a <= 0.01) return;
            GraphicsState st = g.Save();
            g.TranslateTransform(dx, 0);
            if (p == 0)
            {
                G.Text(g, "原版光盘", T.F(13, true), T.A(T.Primary, a), new RectangleF(36, 210, 200, 20));
                G.Text(g, "可选镜像文件 .mds / .mdf / .iso / .cue，或已插入、挂载的光驱", T.F(12), T.A(T.OnSurfaceVariant, a), new RectangleF(W - 36 - 420, 210, 420, 20), StringAlignment.Far);
                G.Text(g, "安装选项", T.F(13, true), T.A(T.Primary, a), new RectangleF(36, 464, 200, 20));
                foreach (Widget w in widgets[0]) w.Paint(g, a);
            }
            else if (p == 1) PaintProgress(g, a);
            else PaintDone(g, a);
            g.Restore(st);
        }

        void PaintProgress(Graphics g, float a)
        {
            G.Text(g, stageTitle, T.F(26, true), T.A(T.OnSurface, a), new RectangleF(32, 228, W - 220, 40));
            G.Text(g, string.Format("{0:0}%", progress.Value * 100), T.F(44, true), T.A(T.Primary, a), new RectangleF(W - 232, 218, 200, 56), StringAlignment.Far);
            G.Text(g, stageDetail, T.F(13), T.A(T.OnSurfaceVariant, a), new RectangleF(32, 268, W - 260, 22), StringAlignment.Near, StringAlignment.Center, StringTrimming.EllipsisPath);
            PaintWavy(g, new RectangleF(32, 300, W - 64, 24), progress.F, a);

            var box = new RectangleF(32, 344, W - 64, 270);
            G.Fill(g, G.Round(box, 28), T.A(T.SurfaceLow, a));
            G.Text(g, "安装日志", T.F(13, true), T.A(T.Primary, a), new RectangleF(box.X + 24, box.Y + 16, 200, 20));
            int n = Math.Min(9, logLines.Count);
            for (int i = 0; i < n; i++)
            {
                string line = logLines[logLines.Count - n + i];
                float fade = 0.45f + 0.55f * (i + 1) / n;
                G.Text(g, line, T.F(13), T.A(T.OnSurfaceVariant, a * fade), new RectangleF(box.X + 24, box.Y + 44 + i * 24, box.Width - 48, 22),
                    StringAlignment.Near, StringAlignment.Center, StringTrimming.EllipsisPath);
            }
        }

        // M3 Expressive wavy linear progress indicator
        void PaintWavy(Graphics g, RectangleF r, float v, float a)
        {
            float cy = r.Y + r.Height / 2, x0 = r.X, x1 = r.Right;
            float end = x0 + (x1 - x0) * Math.Max(0, Math.Min(1, v));
            float gap = 8, amp = 3.2f, wl = 34;
            double phase = time * 2 * Math.PI * 0.9;
            if (end - x0 > 2)
            {
                var pts = new List<PointF>();
                for (float x = x0; x <= end; x += 2)
                {
                    float ramp = Math.Min(1, Math.Min((x - x0) / 12, (end - x) / 12 + 0.3f));
                    pts.Add(new PointF(x, cy + (float)(amp * ramp * Math.Sin((x - x0) / wl * 2 * Math.PI - phase))));
                }
                if (pts.Count > 1) using (var p = G.P(T.A(T.Primary, a), 4)) g.DrawLines(p, pts.ToArray());
            }
            if (end + gap < x1 - 4)
            {
                using (var p = G.P(T.A(T.SecondaryContainer, a), 4)) g.DrawLine(p, end + gap, cy, x1 - 2, cy);
                G.Fill(g, G.Cookie(new PointF(x1 - 2, cy), 2, 1, 0, 0), T.A(T.Primary, a));
            }
        }

        void PaintDone(Graphics g, float a)
        {
            float pop = pageT.F;
            var c = new PointF(W / 2, 326);
            G.Fill(g, G.Cookie(c, 66 * (0.6f + 0.4f * pop), 12, 0.07f, (float)time * 12), T.A(T.PrimaryContainer, a));
            G.Fill(g, G.Cookie(c, 44 * pop, 12, 0.0f, 0), T.A(T.Primary, a * 0.18f));
            float k = Math.Max(0, Math.Min(1, (pop - 0.35f) / 0.65f));
            var p1 = new PointF(c.X - 22, c.Y + 1); var p2 = new PointF(c.X - 6, c.Y + 17); var p3 = new PointF(c.X + 24, c.Y - 15);
            using (var pen = G.P(T.A(T.OnPrimaryContainer, a), 7))
            {
                if (k < 0.4f) g.DrawLine(pen, p1, Lerp(p1, p2, k / 0.4f));
                else g.DrawLines(pen, new[] { p1, p2, Lerp(p2, p3, (k - 0.4f) / 0.6f) });
            }
            G.Text(g, "安装完成", T.F(28, true), T.A(T.OnSurface, a), new RectangleF(0, 416, W, 40), StringAlignment.Center);
            G.Text(g, "游戏已安装到 " + (installedTo ?? ""), T.F(13), T.A(T.OnSurfaceVariant, a), new RectangleF(60, 460, W - 120, 22),
                StringAlignment.Center, StringAlignment.Center, StringTrimming.EllipsisPath);
            G.Text(g, "直接运行即可，无需光盘与转区工具。祝你游戏愉快！", T.F(13), T.A(T.OnSurfaceVariant, a), new RectangleF(60, 486, W - 120, 22), StringAlignment.Center);
            foreach (Widget w in widgets[2]) w.Paint(g, a);
        }

        static PointF Lerp(PointF a, PointF b, float t) { return new PointF(a.X + (b.X - a.X) * t, a.Y + (b.Y - a.Y) * t); }

        void PaintOverlay(Graphics g, Overlay o)
        {
            float s = Math.Max(0, o.Show.F);
            if (o.IsMenu)
            {
                RectangleF m = MenuRect(o);
                bool up = m.Y < o.Anchor.Y;
                float hgt = m.Height * Math.Min(1, 0.3f + 0.7f * s);
                RectangleF r = new RectangleF(m.X, up ? m.Bottom - hgt : m.Y, m.Width, hgt);
                float ia = Math.Min(1, s);
                G.Fill(g, G.Round(RectangleF.Inflate(r, 1, 2), 18), T.A(Color.Black, 0.25 * ia));
                G.Fill(g, G.Round(r, 16), T.A(T.SurfaceHigh, ia));
                GraphicsState st = g.Save();
                g.SetClip(r);
                for (int i = 0; i < o.Items.Count; i++)
                {
                    var ir = new RectangleF(m.X + 6, m.Y + 8 + i * 48, m.Width - 12, 48);
                    if (i == o.HoverItem) G.Fill(g, G.Round(ir, 12), T.A(T.OnSurface, 0.08 * ia));
                    G.Text(g, o.Items[i].Key, T.F(14), T.A(T.OnSurface, ia), new RectangleF(ir.X + 14, ir.Y, ir.Width - 28, ir.Height));
                }
                g.Restore(st);
                return;
            }
            using (var b = new SolidBrush(T.A(Color.Black, 0.45 * Math.Min(1, s)))) g.FillRectangle(b, 0, 0, W, H);
            RectangleF d = DialogRect(g, o);
            float sc = 0.86f + 0.14f * s;
            RectangleF dr = new RectangleF(d.X + d.Width * (1 - sc) / 2, d.Y + d.Height * (1 - sc) / 2, d.Width * sc, d.Height * sc);
            float da = Math.Min(1, s * 1.2f);
            G.Fill(g, G.Round(dr, 28), T.A(T.SurfaceHigh, da));
            G.Text(g, o.Title, T.F(22, true), T.A(T.OnSurface, da), new RectangleF(dr.X + 24, dr.Y + 24, dr.Width - 48, 32));
            G.Text(g, o.Body, T.F(14), T.A(T.OnSurfaceVariant, da), new RectangleF(dr.X + 24, dr.Y + 72, dr.Width - 48, dr.Height - 72 - 64),
                StringAlignment.Near, StringAlignment.Near, StringTrimming.Word, true);
            float bx = d.Right - 24;
            for (int i = o.Buttons.Count - 1; i >= 0; i--)
            {
                Button btn = o.Buttons[i];
                float bw = Math.Max(72, G.Measure(g, btn.Label, T.F(14, true)) + 32);
                bx -= bw;
                btn.B = new RectangleF(bx, d.Bottom - 20 - 40, bw, 40);
                bx -= 8;
                if (s > 0.3f) btn.Paint(g, da);
            }
        }
    }
}
