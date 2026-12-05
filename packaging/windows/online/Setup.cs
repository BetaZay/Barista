using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

[assembly: AssemblyTitle("Barista")]
[assembly: AssemblyProduct("Barista")]
[assembly: AssemblyFileVersion(BaristaSetup.Build.Version + ".0")]
[assembly: AssemblyInformationalVersion(BaristaSetup.Build.Version)]
[assembly: AssemblyVersion("1.0.0.0")]

namespace BaristaSetup
{
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            if (args.Length != 0)
            {
                if (args.Length != 1) return 2;
                try
                {
                    if (args[0] == "--uninstall-only")
                    {
                        string product = InstalledProduct();
                        return product == null ? 1605 : (int)Uninstall(product, IntPtr.Zero, true);
                    }
                    if (args[0] != "--verify-only" && args[0] != "--install-only") return 2;
                    using (Package package = Acquire(delegate { }, CancellationToken.None))
                        return args[0] == "--verify-only" ? 0 : (int)Install(package.Path, IntPtr.Zero, true);
                }
                catch (Exception error) { Console.Error.WriteLine(error.Message); return 1; }
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            using (SetupWindow window = new SetupWindow()) Application.Run(window);
            return 0;
        }

        internal static Package Acquire(Action<string, long> progress, CancellationToken cancel)
        {
            using (Stream input = typeof(Program).Assembly.GetManifestResourceStream("BaristaSetup.BaristaOnline.msi"))
                return Package.Acquire(input, Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                    Build.Size, Build.Sha256, progress, cancel);
        }

        internal static uint Install(string path, IntPtr owner, bool quiet)
        {
            MsiSetInternalUI(quiet ? 0x202u : 3u, ref owner); // NONE|UACONLY or BASIC.
            string properties = "REBOOT=ReallySuppress";
            string previous = InstalledProduct();
            if (previous != null)
            {
                string app = RegisteredApp(previous);
                if (app != null)
                    properties += " INSTALL_ROOT=\"" + Directory.GetParent(Path.GetDirectoryName(app)).FullName + "\"";
            }
            return MsiInstallProduct(path, properties);
        }

        internal static string InstalledProduct()
        {
            string found = null;
            for (uint index = 0; ; ++index)
            {
                StringBuilder product = new StringBuilder(39);
                uint result = MsiEnumRelatedProducts(Build.Upgrade, 0, index, product);
                if (result == 259) return found; // ERROR_NO_MORE_ITEMS
                if (result != 0) throw new Win32Exception((int)result);

                // Related products can include per-user and advertised packages.
                // Both Barista editions register a per-machine InstalledProductName.
                StringBuilder name = new StringBuilder(256);
                uint length = (uint)name.Capacity;
                result = MsiGetProductInfoEx(product.ToString(), null, 4, "InstalledProductName", name, ref length);
                if (result == 1605 || result == 1608) continue;
                if (result != 0) throw new Win32Exception((int)result);
                if (!String.Equals(name.ToString(), "Barista", StringComparison.Ordinal)) continue;
                if (found != null) throw new InvalidOperationException("Multiple Barista installations were found. Use Windows Settings → Apps → Installed apps to choose one.");
                found = product.ToString();
            }
        }

        internal static uint Uninstall(string product, IntPtr owner, bool quiet)
        {
            // An upgrade can replace the product while the confirmation dialog is open.
            if (product == null || !String.Equals(product, InstalledProduct(), StringComparison.OrdinalIgnoreCase)) return 1605;
            MsiSetInternalUI(quiet ? 0x202u : 3u, ref owner);
            return MsiConfigureProductEx(product, 0, 2, "REBOOT=ReallySuppress"); // INSTALLSTATE_ABSENT
        }

        private static string RegisteredApp(string product)
        {
            // Only the component registered by this exact per-machine product.
            StringBuilder path = new StringBuilder(32768);
            uint length = (uint)path.Capacity;
            if (MsiGetComponentPathEx(product, Build.Component, null, 4, path, ref length) != 3) return null;
            string app = path.ToString();
            if (!System.IO.Path.IsPathRooted(app) || !String.Equals(System.IO.Path.GetFileName(app), "Barista.exe", StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("The registered Barista application path is invalid.");
            return app;
        }

        internal static void OpenInstalledApp()
        {
            string app = RegisteredApp(Build.Product);
            if (app == null) throw new InvalidOperationException("Barista’s installed application could not be located.");
            Process.Start(new ProcessStartInfo(app) { UseShellExecute = true, WorkingDirectory = System.IO.Path.GetDirectoryName(app) });
        }

        [DllImport("msi.dll", ExactSpelling = true)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern uint MsiSetInternalUI(uint level, ref IntPtr owner);
        [DllImport("msi.dll", CharSet = CharSet.Unicode)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern uint MsiInstallProduct(string path, string properties);
        [DllImport("msi.dll", CharSet = CharSet.Unicode)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern uint MsiEnumRelatedProducts(string upgrade, uint reserved, uint index, StringBuilder product);
        [DllImport("msi.dll", CharSet = CharSet.Unicode)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern uint MsiGetProductInfoEx(string product, string sid, uint context, string property, StringBuilder value, ref uint length);
        [DllImport("msi.dll", CharSet = CharSet.Unicode)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern uint MsiConfigureProductEx(string product, int level, int state, string properties);
        [DllImport("msi.dll", CharSet = CharSet.Unicode)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern int MsiGetComponentPathEx(string product, string component, string sid, uint context, StringBuilder path, ref uint length);
    }

    // Shared colours with the Barista app: paper ground, white card, ink text, one blue.
    internal static class Palette
    {
        internal static readonly Color Ground = Color.FromArgb(0xED, 0xEF, 0xEA);
        internal static readonly Color Card = Color.White;
        internal static readonly Color Ink = Color.FromArgb(0x17, 0x21, 0x2B);
        internal static readonly Color Secondary = Color.FromArgb(0x3D, 0x48, 0x42);
        internal static readonly Color Muted = Color.FromArgb(0x52, 0x5E, 0x57);
        internal static readonly Color Line = Color.FromArgb(0xCB, 0xD2, 0xCA);
        internal static readonly Color Track = Color.FromArgb(0xE2, 0xE6, 0xE0);
        internal static readonly Color Accent = Color.FromArgb(0x0A, 0x6F, 0xB3);
        internal static readonly Color AccentHover = Color.FromArgb(0x08, 0x54, 0x8A);
        internal static readonly Color Disabled = Color.FromArgb(0x7B, 0x86, 0x7F);

        // Scales a 96-DPI length to the surface being painted (compatible with .NET Framework 4.0 csc).
        internal static int Px(Graphics g, int logical) { return (int)Math.Round(logical * g.DpiX / 96f); }

        internal static System.Drawing.Drawing2D.GraphicsPath Rounded(Rectangle bounds, int radius)
        {
            var path = new System.Drawing.Drawing2D.GraphicsPath();
            int d = radius * 2;
            path.AddArc(bounds.X, bounds.Y, d, d, 180, 90);
            path.AddArc(bounds.Right - d, bounds.Y, d, d, 270, 90);
            path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
            path.AddArc(bounds.X, bounds.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        }
    }

    // A white rounded card on the paper ground.
    internal sealed class CardPanel : Panel
    {
        internal CardPanel() { DoubleBuffered = true; BackColor = Palette.Ground; }
        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            using (var path = Palette.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), Palette.Px(e.Graphics, 18)))
            using (var fill = new SolidBrush(Palette.Card))
                e.Graphics.FillPath(fill, path);
        }
    }

    // A thin progress bar in the app's colours; Marquee sweeps while Windows Installer works.
    internal sealed class ThinProgress : Control
    {
        private readonly System.Windows.Forms.Timer sweep = new System.Windows.Forms.Timer { Interval = 30 };
        private int value, maximum = 1000, offset;
        private ProgressBarStyle style = ProgressBarStyle.Blocks;
        internal ThinProgress()
        {
            DoubleBuffered = true;
            BackColor = Palette.Card;
            Height = 6;
            sweep.Tick += delegate { offset = (offset + Math.Max(4, Width / 60)) % Math.Max(1, Width + Width / 3); Invalidate(); };
            AccessibleRole = AccessibleRole.ProgressBar;
            AccessibleName = "Setup progress";
        }
        internal int Maximum { get { return maximum; } set { maximum = Math.Max(1, value); Invalidate(); } }
        internal int Value { get { return value; } set { this.value = Math.Max(0, Math.Min(maximum, value)); AccessibleDescription = (100 * this.value / maximum) + "%"; Invalidate(); } }
        internal ProgressBarStyle Style
        {
            get { return style; }
            set { style = value; sweep.Enabled = value == ProgressBarStyle.Marquee; offset = 0; Invalidate(); }
        }
        protected override void Dispose(bool disposing) { if (disposing) sweep.Dispose(); base.Dispose(disposing); }
        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            int radius = Math.Max(1, Height / 2);
            using (var track = new SolidBrush(Palette.Track))
            using (var path = Palette.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), radius))
                e.Graphics.FillPath(track, path);
            Rectangle bar;
            if (style == ProgressBarStyle.Marquee)
            {
                int width = Width / 3;
                bar = new Rectangle(offset - width, 0, width, Height - 1);
                bar.Intersect(new Rectangle(0, 0, Width - 1, Height - 1));
            }
            else bar = new Rectangle(0, 0, (int)((long)(Width - 1) * value / maximum), Height - 1);
            if (bar.Width < Height) return;
            using (var fill = new SolidBrush(Palette.Accent))
            using (var path = Palette.Rounded(bar, radius))
                e.Graphics.FillPath(fill, path);
        }
    }

    // Download → Install → Open, drawn like the app's connection path.
    internal sealed class StepTrack : Control
    {
        private static readonly string[] Names = { "Download", "Install", "Open" };
        private int step;
        internal StepTrack()
        {
            DoubleBuffered = true;
            BackColor = Palette.Ground;
            AccessibleRole = AccessibleRole.StaticText;
        }
        internal int Step
        {
            get { return step; }
            set { step = value; AccessibleName = step > 0 ? "Step " + step + " of 3: " + Names[step - 1] : "Not started"; Invalidate(); }
        }
        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            int dot = Palette.Px(g, 12), slot = Width / Names.Length;
            int y = Palette.Px(g, 2);
            for (int i = 0; i < Names.Length; ++i)
            {
                int cx = slot * i + slot / 2;
                bool lit = i < step;
                if (i + 1 < Names.Length)
                    using (var line = new Pen(i + 1 < step ? Palette.Accent : Palette.Line, Palette.Px(g, 2)))
                        g.DrawLine(line, cx + dot / 2 + 2, y + dot / 2, cx + slot - dot / 2 - 2, y + dot / 2);
                var circle = new Rectangle(cx - dot / 2, y, dot, dot);
                using (var fill = new SolidBrush(lit ? Palette.Accent : Palette.Card)) g.FillEllipse(fill, circle);
                using (var ring = new Pen(lit ? Palette.Accent : Palette.Line, Palette.Px(g, 2))) g.DrawEllipse(ring, circle);
                TextRenderer.DrawText(g, Names[i], Font, new Rectangle(slot * i, y + dot + Palette.Px(g, 4), slot, Font.Height + 2),
                    lit || i == step ? Palette.Ink : Palette.Muted, TextFormatFlags.HorizontalCenter | TextFormatFlags.NoPadding);
            }
        }
    }

    internal sealed class SetupWindow : Form
    {
        private readonly Label status = new Label { AutoSize = true, MaximumSize = new Size(400, 0), ForeColor = Palette.Secondary, BackColor = Palette.Card };
        private readonly ThinProgress progress = new ThinProgress { Dock = DockStyle.Fill, Maximum = 1000 };
        private readonly Button action = new Button { Text = "Install", AutoSize = true };
        private readonly Button cancel = new Button { Text = "Cancel", AutoSize = true, Enabled = false };
        private readonly Button remove = new Button { Text = "Uninstall…", AutoSize = true, Visible = false };
        private readonly StepTrack steps = new StepTrack { Dock = DockStyle.Fill };
        private string installedProduct;
        private CancellationTokenSource transfer;
        private bool installing, closeRequested, installed;

        private static void Style(Button button, bool primary)
        {
            button.FlatStyle = FlatStyle.Flat;
            button.UseVisualStyleBackColor = false;
            button.Padding = new Padding(10, 4, 10, 4);
            button.MinimumSize = new Size(96, 36);
            button.Cursor = Cursors.Hand;
            button.FlatAppearance.BorderSize = primary ? 0 : 1;
            button.FlatAppearance.BorderColor = Palette.Line;
            button.BackColor = primary ? Palette.Accent : Palette.Card;
            button.ForeColor = primary ? Color.White : Palette.Ink;
            button.FlatAppearance.MouseOverBackColor = primary ? Palette.AccentHover : Color.FromArgb(0xF4, 0xF6, 0xF3);
            button.FlatAppearance.MouseDownBackColor = primary ? Palette.AccentHover : Color.FromArgb(0xE9, 0xEC, 0xE7);
            if (primary) button.Font = new Font(button.Font, FontStyle.Bold);
            button.EnabledChanged += delegate
            {
                button.BackColor = !button.Enabled ? Color.FromArgb(0xF1, 0xF3, 0xEF) : primary ? Palette.Accent : Palette.Card;
                button.ForeColor = !button.Enabled ? Palette.Disabled : primary ? Color.White : Palette.Ink;
            };
        }

        internal SetupWindow()
        {
            Text = "Barista setup";
            Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleMode = AutoScaleMode.Dpi;
            Font = SystemFonts.MessageBoxFont;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            BackColor = Palette.Ground;
            ForeColor = Palette.Ink;
            ClientSize = new Size(500, 330);
            Style(action, true);
            Style(cancel, false);
            Style(remove, false);
            remove.FlatAppearance.BorderSize = 0;
            remove.BackColor = Palette.Ground;
            remove.ForeColor = Palette.Accent;
            remove.FlatAppearance.MouseOverBackColor = Palette.Ground;

            TableLayoutPanel layout = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(20, 16, 20, 18), ColumnCount = 1, RowCount = 3, BackColor = Palette.Ground };
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 44));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));

            TableLayoutPanel header = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 3, RowCount = 1, Margin = new Padding(0), BackColor = Palette.Ground };
            header.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 38));
            header.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            header.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 252));
            PictureBox logo = new PictureBox { Image = new Icon(Icon, 32, 32).ToBitmap(), SizeMode = PictureBoxSizeMode.Zoom, Size = new Size(28, 28), Margin = new Padding(0, 4, 0, 0) };
            header.Controls.Add(logo, 0, 0);
            header.Controls.Add(new Label { Text = "Barista", AutoSize = true, Font = new Font(Font.FontFamily, 12f, FontStyle.Bold), Margin = new Padding(0, 7, 0, 0) }, 1, 0);
            header.Controls.Add(steps, 2, 0);
            layout.Controls.Add(header, 0, 0);

            CardPanel card = new CardPanel { Dock = DockStyle.Fill, Margin = new Padding(0, 6, 0, 14), Padding = new Padding(22, 20, 22, 22) };
            TableLayoutPanel body = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 4, BackColor = Palette.Card };
            body.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            body.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            body.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            body.RowStyles.Add(new RowStyle(SizeType.Absolute, 8));
            body.Controls.Add(new Label { AutoSize = true, Text = "Install Barista " + Build.Version, Font = new Font(Font.FontFamily, 14f, FontStyle.Bold), BackColor = Palette.Card, Margin = new Padding(0) });
            status.Text = "On first launch, Barista downloads Ubuntu to run the Linux Wi-Fi drivers that let your USB adapter create a private network for the GamePad.";
            try
            {
                installedProduct = Program.InstalledProduct();
                remove.Visible = installedProduct != null;
                if (installedProduct != null)
                    status.Text = "Barista is already installed. You can run this installer again or uninstall Barista.";
            }
            catch (Exception error) { status.Text = error.Message; }
            status.Margin = new Padding(0, 10, 0, 6);
            body.Controls.Add(status);
            body.Controls.Add(new Panel { Dock = DockStyle.Fill, BackColor = Palette.Card });
            body.Controls.Add(progress);
            card.Controls.Add(body);
            layout.Controls.Add(card, 0, 1);

            TableLayoutPanel buttons = new TableLayoutPanel { Dock = DockStyle.Fill, AutoSize = true, ColumnCount = 4, RowCount = 1, Margin = new Padding(0), BackColor = Palette.Ground };
            buttons.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            buttons.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            buttons.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            buttons.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            remove.Margin = new Padding(0);
            cancel.Margin = new Padding(0, 0, 8, 0);
            action.Margin = new Padding(0);
            buttons.Controls.Add(remove, 0, 0);
            buttons.Controls.Add(cancel, 2, 0);
            buttons.Controls.Add(action, 3, 0);
            layout.Controls.Add(buttons, 0, 2);
            Controls.Add(layout);
            AcceptButton = action;
            action.Click += Run;
            remove.Click += Remove;
            cancel.Click += delegate { if (transfer != null) transfer.Cancel(); };
            FormClosing += delegate(object sender, FormClosingEventArgs e)
            {
                if (transfer == null && !installing) return;
                e.Cancel = true;
                if (!installing) { closeRequested = true; transfer.Cancel(); }
            };
        }

        private async void Remove(object sender, EventArgs args)
        {
            if (MessageBox.Show(this, "Remove Barista, its Windows service and its Linux environment? Your saved GamePad pairings and settings will be kept.",
                    "Uninstall Barista", MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) != DialogResult.Yes) return;
            installing = true;
            action.Enabled = remove.Enabled = false;
            progress.Style = ProgressBarStyle.Marquee;
            status.Text = "Windows Installer is removing Barista…";
            IntPtr owner = Handle;
            try
            {
                uint result = await Task.Run(() => Program.Uninstall(installedProduct, owner, false));
                if (result != 0 && result != 3010) throw new Win32Exception((int)result);
                remove.Visible = false;
                action.Text = "Close";
                action.Click -= Run;
                action.Click += delegate { Close(); };
                status.Text = result == 3010 ? "Restart Windows to finish removing Barista." : "Barista was uninstalled.";
            }
            catch (Exception error) { status.Text = error.Message; }
            finally
            {
                installing = false;
                progress.Style = ProgressBarStyle.Blocks;
                action.Enabled = remove.Enabled = true;
            }
        }

        private void OpenBarista()
        {
            try { Program.OpenInstalledApp(); Close(); }
            catch (Exception error) { status.Text = "Barista is installed. " + error.Message; action.Text = "Open Barista"; }
        }

        private async void Run(object sender, EventArgs args)
        {
            if (installed) { OpenBarista(); return; }
            action.Enabled = false;
            remove.Enabled = false;
            cancel.Enabled = true;
            progress.Value = 0;
            steps.Step = 1;
            status.Text = "Preparing the installer…";
            Exception failure = null;
            uint result = 0;
            using (transfer = new CancellationTokenSource())
            {
                CancellationToken token = transfer.Token;
                SynchronizationContext ui = SynchronizationContext.Current;
                Action<string, long> report = delegate(string phase, long count)
                {
                    ui.Post(delegate
                    {
                        if (installing || transfer == null || token.IsCancellationRequested) return;
                        status.Text = phase + "…";
                        progress.Value = (int)(1000 * count / Build.Size);
                    }, null);
                };
                try
                {
                    using (Package package = await Task.Run(() => Program.Acquire(report, token)))
                    {
                        token.ThrowIfCancellationRequested();
                        installing = true;
                        cancel.Enabled = false;
                        steps.Step = 2;
                        status.Text = "Windows Installer is installing Barista…";
                        progress.Value = 1000;
                        IntPtr owner = Handle;
                        result = await Task.Run(() => Program.Install(package.Path, owner, false));
                    }
                }
                catch (Exception error) { failure = error; }
            }
            bool canceled = transfer.IsCancellationRequested || result == 1602;
            transfer = null;
            installing = false;
            cancel.Enabled = false;
            action.Enabled = true;
            remove.Enabled = true;
            if (closeRequested) { Close(); return; }
            if (failure != null || canceled || (result != 0 && result != 3010))
            {
                status.Text = canceled ? "Setup was canceled." : failure != null ? failure.Message
                    : "Windows Installer: " + new Win32Exception((int)result).Message + " (" + result + ")";
                action.Text = "Try again";
                steps.Step = 0;
                return;
            }
            installed = true;
            steps.Step = 3;
            remove.Visible = false;
            if (result == 3010)
            {
                status.Text = "Barista is installed. Restart Windows to finish setup.";
                action.Text = "Close";
                action.Click -= Run;
                action.Click += delegate { Close(); };
            }
            else OpenBarista();
        }
    }
}
