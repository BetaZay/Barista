using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Threading;
using Microsoft.Win32.SafeHandles;

namespace BaristaSetup
{
    // Windows Installer accepts a path. Keep its local directory chain and the
    // exact verified file open until the install transaction returns.
    internal sealed class Package : IDisposable
    {
        internal readonly string Path;
        private readonly string stagingFolder;
        private readonly List<SafeFileHandle> directories = new List<SafeFileHandle>();
        private SafeFileHandle stagingHandle;
        private FileStream verified;
        private bool created, folderCreated;

        private Package(string directory)
        {
            directory = System.IO.Path.GetFullPath(directory);
            string root = System.IO.Path.GetPathRoot(directory);
            if (root.Length != 3 || new DriveInfo(root).DriveType != DriveType.Fixed)
                throw new IOException("Setup needs a local fixed drive for its working file.");
            stagingFolder = System.IO.Path.Combine(directory, "Barista-" + Guid.NewGuid().ToString("N"));
            // Windows Installer remembers the MSI's filename for maintenance.
            Path = System.IO.Path.Combine(stagingFolder, "BaristaOnline.msi");
            try
            {
                string parent = root;
                foreach (string part in directory.Substring(root.Length).Split(new[] { '\\' }, StringSplitOptions.RemoveEmptyEntries))
                {
                    parent = System.IO.Path.Combine(parent, part);
                    directories.Add(PinDirectory(parent));
                }
                if (!CreateDirectory(stagingFolder, IntPtr.Zero)) throw new Win32Exception(Marshal.GetLastWin32Error());
                folderCreated = true;
                stagingHandle = PinDirectory(stagingFolder);
            }
            catch { Dispose(); throw; }
        }

        private static SafeFileHandle PinDirectory(string path)
        {
            // FILE_READ_ATTRIBUTES, FILE_SHARE_READ (no WRITE/DELETE),
            // OPEN_EXISTING, BACKUP_SEMANTICS | OPEN_REPARSE_POINT.
            SafeFileHandle handle = CreateFile(path, 0x80, 1, IntPtr.Zero, 3, 0x02200000, IntPtr.Zero);
            if (handle.IsInvalid)
            {
                int error = Marshal.GetLastWin32Error();
                handle.Dispose();
                throw new Win32Exception(error, "Could not secure the local setup folder.");
            }
            try
            {
                FileInformation info;
                if (!GetFileInformationByHandle(handle, out info)) throw new Win32Exception(Marshal.GetLastWin32Error());
                if ((info.Attributes & 0x410) != 0x10) throw new IOException("Setup needs a local working folder without directory links.");
                return handle;
            }
            catch { handle.Dispose(); throw; }
        }

        internal static Package Acquire(Stream input, string stageDirectory, long size, string digest,
            Action<string, long> progress, CancellationToken cancel)
        {
            if (input == null) throw new InvalidDataException("The installer payload is missing. Download BaristaSetup.exe again.");
            Package package = new Package(stageDirectory);
            try
            {
                cancel.ThrowIfCancellationRequested();
                using (FileStream output = new FileStream(package.Path, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                {
                    package.created = true;
                    Transfer(input, output, size, "Extracting Barista", progress, cancel);
                }
                // Reopen without write/delete sharing. Hash this handle, then
                // retain it across Windows Installer's request for elevation.
                // Open the leaf itself, never a reparse target substituted
                // between closing the writer and acquiring the read lease.
                SafeFileHandle file = CreateFile(package.Path, 0x80000000, 1, IntPtr.Zero, 3, 0x00200000, IntPtr.Zero);
                if (file.IsInvalid)
                {
                    int error = Marshal.GetLastWin32Error();
                    file.Dispose();
                    throw new Win32Exception(error, "Could not secure the installer for verification.");
                }
                package.verified = new FileStream(file, FileAccess.Read);
                FileInformation info;
                if (!GetFileInformationByHandle(file, out info)) throw new Win32Exception(Marshal.GetLastWin32Error());
                if ((info.Attributes & 0x410) != 0) throw new IOException("The installer must be an ordinary local file.");
                CheckLength(package.verified.Length, size);
                using (SHA256 sha = SHA256.Create())
                using (CryptoStream hash = new CryptoStream(Stream.Null, sha, CryptoStreamMode.Write))
                {
                    Transfer(package.verified, hash, size, "Verifying the installer", progress, cancel);
                    hash.FlushFinalBlock();
                    if (!String.Equals(BitConverter.ToString(sha.Hash).Replace("-", ""), digest, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("The installer failed its SHA-256 check. Download BaristaSetup.exe again.");
                }
                cancel.ThrowIfCancellationRequested();
                return package;
            }
            catch { package.Dispose(); throw; }
        }

        private static void CheckLength(long actual, long expected)
        {
            if (actual != expected)
                throw new InvalidDataException("The installer size does not match this version of Barista.");
        }

        private static void Transfer(Stream input, Stream output, long size, string phase, Action<string, long> progress, CancellationToken cancel)
        {
            byte[] buffer = new byte[128 * 1024];
            long total = 0;
            Stopwatch clock = Stopwatch.StartNew();
            progress(phase, total);
            while (true)
            {
                cancel.ThrowIfCancellationRequested();
                int count = input.Read(buffer, 0, buffer.Length);
                if (count == 0) break;
                if (count > size - total) CheckLength(total + count, size);
                output.Write(buffer, 0, count);
                total += count;
                if (clock.ElapsedMilliseconds >= 150) { progress(phase, total); clock.Restart(); }
            }
            cancel.ThrowIfCancellationRequested();
            CheckLength(total, size);
            progress(phase, total);
        }

        public void Dispose()
        {
            try
            {
                if (verified != null) { verified.Dispose(); verified = null; }
                if (created)
                {
                    try { File.Delete(Path); } catch (IOException) { } catch (UnauthorizedAccessException) { }
                    created = false;
                }
            }
            finally
            {
                if (stagingHandle != null) { stagingHandle.Dispose(); stagingHandle = null; }
                if (folderCreated)
                {
                    try { Directory.Delete(stagingFolder); } catch (IOException) { } catch (UnauthorizedAccessException) { }
                    folderCreated = false;
                }
                for (int i = directories.Count - 1; i >= 0; --i) directories[i].Dispose();
                directories.Clear();
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct FileInformation
        {
            internal uint Attributes;
            internal System.Runtime.InteropServices.ComTypes.FILETIME Creation, Access, Write;
            internal uint Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool CreateDirectory(string name, IntPtr security);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool GetFileInformationByHandle(SafeFileHandle handle, out FileInformation information);
    }
}
