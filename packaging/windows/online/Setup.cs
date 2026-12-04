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

    internal sealed class SetupWindow : Form
    {
        private readonly Label status = new Label { AutoSize = true, MaximumSize = new Size(430, 0) };
        private readonly ProgressBar progress = new ProgressBar { Dock = DockStyle.Fill, Maximum = 1000 };
        private readonly Button action = new Button { Text = "Install", AutoSize = true };
        private readonly Button cancel = new Button { Text = "Cancel", AutoSize = true, Enabled = false };
        private readonly Button remove = new Button { Text = "Uninstall…", AutoSize = true, Visible = false };
        private string installedProduct;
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
            layout.Controls.Add(new Label { AutoSize = true, Text = "Barista " + Build.Version + " Setup", Font = new Font(Font.FontFamily, 16) });
            status.Text = "On first launch, Barista downloads Ubuntu to run the Linux Wi-Fi drivers that let your USB adapter create a private network for the GamePad.";
            try
            {
                installedProduct = Program.InstalledProduct();
                remove.Visible = installedProduct != null;
                if (installedProduct != null)
                    status.Text = "Barista is already installed. You can run this installer again or uninstall Barista.";
            }
            catch (Exception error) { status.Text = error.Message; }
            status.Margin = new Padding(3, 12, 3, 6);
            layout.Controls.Add(status);
            layout.Controls.Add(progress);
            FlowLayoutPanel buttons = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, AutoSize = true, Dock = DockStyle.Fill, Padding = new Padding(0, 10, 0, 0) };
            buttons.Controls.Add(action);
            buttons.Controls.Add(cancel);
            buttons.Controls.Add(remove);
            layout.Controls.Add(buttons);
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
            remove.Enabled = true;
            if (closeRequested) { Close(); return; }
            if (failure != null || canceled || (result != 0 && result != 3010))
            {
                status.Text = canceled ? "Setup was canceled." : failure != null ? failure.Message
                    : "Windows Installer: " + new Win32Exception((int)result).Message + " (" + result + ")";
                action.Text = "Try again";
                return;
            }
            installed = true;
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
