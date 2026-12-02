using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Net;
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
            Path = System.IO.Path.Combine(stagingFolder, "Barista.msi");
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

        internal static Package Acquire(string localMsi, string stageDirectory, Uri stable, Uri preview,
            Func<Uri, bool> allowed, long size, string digest, Action<string, long> progress, CancellationToken cancel)
        {
            Package package = new Package(stageDirectory);
            try
            {
                cancel.ThrowIfCancellationRequested();
                using (FileStream output = new FileStream(package.Path, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                {
                    package.created = true;
                    if (File.Exists(localMsi))
                    {
                        using (FileStream input = File.OpenRead(localMsi))
                        {
                            CheckLength(input.Length, size);
                            Transfer(input, output, size, "Reading the local installer", progress, cancel);
                        }
                    }
                    else if (stable != null)
                    {
                        ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
                        if (!CopyRemote(stable, allowed, size, output, progress, cancel) &&
                            !CopyRemote(preview, allowed, size, output, progress, cancel))
                            throw new IOException("The installer for this version hasn’t been published yet.");
                    }
                    else
                        throw new FileNotFoundException("Place this development build’s Barista.msi beside BaristaSetup.exe, then try again.");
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
                        throw new InvalidDataException("The installer failed its SHA-256 check. Get the matching Barista.msi or download it again.");
                }
                cancel.ThrowIfCancellationRequested();
                return package;
            }
            catch { package.Dispose(); throw; }
        }

        internal static bool ReleaseUri(Uri uri)
        {
            return uri != null && uri.IsAbsoluteUri && uri.Scheme == Uri.UriSchemeHttps && uri.IsDefaultPort
                && uri.UserInfo.Length == 0 && (uri.Host == "github.com" || uri.Host == "release-assets.githubusercontent.com"
                    || uri.Host == "objects.githubusercontent.com");
        }

        // False means this exact release returned HTTP 404 before any bytes
        // were written. Transport, trust and hash failures never change tags.
        private static bool CopyRemote(Uri uri, Func<Uri, bool> allowed, long size, Stream output,
            Action<string, long> progress, CancellationToken cancel)
        {
            for (int redirects = 0; redirects < 8; ++redirects)
            {
                cancel.ThrowIfCancellationRequested();
                if (!allowed(uri)) throw new IOException("The release redirected to an unexpected address.");
                HttpWebRequest request = (HttpWebRequest)WebRequest.Create(uri);
                request.AllowAutoRedirect = false;
                request.UserAgent = "BaristaSetup";
                request.Timeout = 30000;
                request.ReadWriteTimeout = 30000;
                using (cancel.Register(request.Abort))
                {
                    try
                    {
                        using (HttpWebResponse response = (HttpWebResponse)request.GetResponse())
                        {
                            int status = (int)response.StatusCode;
                            if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
                            {
                                if (!Uri.TryCreate(uri, response.Headers["Location"], out uri))
                                    throw new IOException("The release supplied an invalid redirect.");
                                continue;
                            }
                            if (status != 200) throw new IOException("Unexpected download response: HTTP " + status);
                            if (response.ContentLength >= 0) CheckLength(response.ContentLength, size);
                            using (Stream input = response.GetResponseStream())
                                Transfer(input, output, size, "Downloading Barista", progress, cancel);
                            return true;
                        }
                    }
                    catch (WebException error)
                    {
                        using (HttpWebResponse response = error.Response as HttpWebResponse)
                        {
                            cancel.ThrowIfCancellationRequested();
                            if (response != null && response.StatusCode == HttpStatusCode.NotFound) return false;
                        }
                        throw;
                    }
                }
            }
            throw new IOException("The release redirected too many times.");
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
