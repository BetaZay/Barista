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
                if (args.Length != 1 || (args[0] != "--verify-only" && args[0] != "--install-only")) return 2;
                try
                {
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
            string baseUrl = "https://github.com/BetaZay/Barista/releases/download/";
            bool development = new Version(Build.Version).Build == 0;
            return Package.Acquire(System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Barista.msi"),
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                development ? null : new Uri(baseUrl + "v" + Build.Version + "/Barista.msi"),
                development ? null : new Uri(baseUrl + "build-" + Build.Version + "/Barista.msi"),
                Package.ReleaseUri, Build.Size, Build.Sha256, progress, cancel);
        }

        internal static uint Install(string path, IntPtr owner, bool quiet)
        {
            MsiSetInternalUI(quiet ? 0x202u : 3u, ref owner); // NONE|UACONLY or BASIC.
            return MsiInstallProduct(path, "REBOOT=ReallySuppress");
        }

        internal static void OpenInstalledApp()
        {
            // Only the component registered by this exact per-machine product.
            StringBuilder path = new StringBuilder(32768);
            uint length = (uint)path.Capacity;
            if (MsiGetComponentPathEx(Build.Product, Build.Component, null, 4, path, ref length) != 3)
                throw new InvalidOperationException("Barista’s installed application could not be located.");
            string app = path.ToString();
            if (!System.IO.Path.IsPathRooted(app) || !String.Equals(System.IO.Path.GetFileName(app), "Barista.exe", StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("The registered Barista application path is invalid.");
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
        private static extern int MsiGetComponentPathEx(string product, string component, string sid, uint context, StringBuilder path, ref uint length);
    }

    internal sealed class SetupWindow : Form
    {
        private readonly Label status = new Label { AutoSize = true, MaximumSize = new Size(430, 0) };
        private readonly ProgressBar progress = new ProgressBar { Dock = DockStyle.Fill, Maximum = 1000 };
        private readonly Button action = new Button { Text = "Install", AutoSize = true };
        private readonly Button cancel = new Button { Text = "Cancel", AutoSize = true, Enabled = false };
        private CancellationTokenSource transfer;
        private bool installing, closeRequested, installed;

        internal SetupWindow()
        {
            Text = "Barista";
            Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleMode = AutoScaleMode.Dpi;
            Font = SystemFonts.MessageBoxFont;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            ClientSize = new Size(480, 230);
            TableLayoutPanel layout = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(20), ColumnCount = 1, RowCount = 4 };
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 18));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.Controls.Add(new Label { AutoSize = true, Text = "Install Barista " + Build.Version, Font = new Font(Font.FontFamily, 16) });
            bool local = File.Exists(System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Barista.msi"));
            status.Text = local ? "Install from the Barista.msi beside this setup program."
                : new Version(Build.Version).Build == 0 ? "Place Barista.msi beside this development setup program."
                : String.Format("Setup will download the {0:N0} MB Windows installer.", Build.Size / 1000000.0);
            status.Margin = new Padding(3, 12, 3, 6);
            layout.Controls.Add(status);
            layout.Controls.Add(progress);
            FlowLayoutPanel buttons = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, AutoSize = true, Dock = DockStyle.Fill, Padding = new Padding(0, 10, 0, 0) };
            buttons.Controls.Add(action);
            buttons.Controls.Add(cancel);
            layout.Controls.Add(buttons);
            Controls.Add(layout);
            AcceptButton = action;
            action.Click += Run;
            cancel.Click += delegate { if (transfer != null) transfer.Cancel(); };
            FormClosing += delegate(object sender, FormClosingEventArgs e)
            {
                if (transfer == null) return;
                e.Cancel = true;
                if (!installing) { closeRequested = true; transfer.Cancel(); }
            };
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
            cancel.Enabled = true;
            progress.Value = 0;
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
            if (closeRequested) { Close(); return; }
            if (failure != null || canceled || (result != 0 && result != 3010))
            {
                status.Text = canceled ? "Setup was canceled." : failure != null ? failure.Message
                    : "Windows Installer: " + new Win32Exception((int)result).Message + " (" + result + ")";
                action.Text = "Try again";
                return;
            }
            installed = true;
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
