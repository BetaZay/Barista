using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace BaristaSetup
{
    internal static class PackageTest
    {
        private static readonly byte[] Data = Encoding.UTF8.GetBytes("Barista installer fixture");
        private static string hash, local, stage;

        private static void Expect<T>(Action action) where T : Exception
        {
            try { action(); } catch (T) { return; }
            throw new Exception("Expected " + typeof(T).Name);
        }

        private static Package Read(Uri stable, Uri preview, Action<string, long> progress, CancellationToken token)
        {
            return Package.Acquire(local, stage, stable, preview, u => u.IsLoopback,
                Data.Length, hash, progress, token);
        }

        private static void NoLeftovers()
        {
            if (Directory.GetFileSystemEntries(stage).Length != 0) throw new Exception("Staging file was left behind");
        }

        private static void TestLocal()
        {
            File.WriteAllBytes(local, Data);
            using (Package p = Read(null, null, delegate { }, CancellationToken.None))
            {
                if (File.ReadAllText(p.Path) != Encoding.UTF8.GetString(Data)) throw new Exception("Wrong staged content");
                Expect<IOException>(() => File.OpenWrite(p.Path).Dispose());
                Expect<IOException>(() => File.Delete(p.Path));
                Expect<IOException>(() => Directory.Move(stage, stage + "-moved"));
            }
            NoLeftovers();
            File.WriteAllBytes(local, new byte[Data.Length]);
            Expect<InvalidDataException>(() => Read(null, null, delegate { }, CancellationToken.None));
            File.WriteAllBytes(local, new byte[1]);
            Expect<InvalidDataException>(() => Read(null, null, delegate { }, CancellationToken.None));
            File.WriteAllBytes(local, Data);
            foreach (string step in new[] { "Reading the local installer", "Verifying the installer" })
            {
                using (CancellationTokenSource cancel = new CancellationTokenSource())
                    Expect<OperationCanceledException>(() => Read(null, null, (phase, done) => { if (phase == step) cancel.Cancel(); }, cancel.Token));
                NoLeftovers();
            }
            File.Delete(local);
            Expect<FileNotFoundException>(() => Read(null, null, delegate { }, CancellationToken.None));
            NoLeftovers();
        }

        private static string Http(string status, string body, string headers)
        {
            return "HTTP/1.0 " + status + "\r\nConnection: close\r\n" + headers + "\r\n" + body;
        }

        // The test process alone accepts loopback URLs. Release executables
        // only accept the compiled GitHub hosts, including on redirects.
        private static void Server(string[] responses, Action<Uri, Uri> check, params string[] paths)
        {
            TcpListener listener = new TcpListener(IPAddress.Loopback, 0);
            listener.Start();
            int port = ((IPEndPoint)listener.LocalEndpoint).Port;
            Uri root = new Uri("http://127.0.0.1:" + port);
            List<string> seen = new List<string>();
            Task serve = Task.Run(delegate
            {
                foreach (string response in responses)
                {
                    using (TcpClient client = listener.AcceptTcpClient())
                    using (NetworkStream network = client.GetStream())
                    using (StreamReader reader = new StreamReader(network, Encoding.ASCII))
                    {
                        seen.Add(reader.ReadLine().Split(' ')[1]);
                        while (!String.IsNullOrEmpty(reader.ReadLine())) { }
                        byte[] bytes = Encoding.ASCII.GetBytes(response);
                        network.Write(bytes, 0, bytes.Length);
                    }
                }
            });
            try
            {
                check(new Uri(root, "/stable"), new Uri(root, "/preview"));
                if (!serve.Wait(5000) || String.Join(",", seen) != String.Join(",", paths))
                    throw new Exception("Unexpected HTTP source selection: " + String.Join(",", seen));
                NoLeftovers();
            }
            finally { listener.Stop(); }
        }

        private static void TestNetwork()
        {
            string body = Encoding.ASCII.GetString(Data);
            string ok = Http("200 OK", body, "Content-Length: " + Data.Length + "\r\n");
            string missing = Http("404 Not Found", "", "Content-Length: 0\r\n");
            Action<Uri, Uri> download = (stable, preview) =>
            {
                using (Package p = Read(stable, preview, delegate { }, CancellationToken.None))
                    if (File.ReadAllText(p.Path) != body) throw new Exception("Downloaded bytes differ");
            };
            Server(new[] { ok }, download, "/stable");
            Server(new[] { missing, ok }, download, "/stable", "/preview");
            Server(new[] { Http("302 Found", "", "Location: /asset\r\n"), ok }, download, "/stable", "/asset");
            Server(new[] { missing, missing }, (s, p) => Expect<IOException>(() => download(s, p)), "/stable", "/preview");
            Server(new[] { Http("503 Unavailable", "", "") }, (s, p) => Expect<WebException>(() => download(s, p)), "/stable");
            Server(new[] { Http("302 Found", "", "Location: https://invalid.example/asset\r\n") },
                (s, p) => Expect<IOException>(() => download(s, p)), "/stable");
            foreach (string invalid in new[] { Http("200 OK", "short", ""), Http("200 OK", body + "X", ""),
                                               Http("200 OK", new string('x', Data.Length), "") })
                Server(new[] { invalid }, (s, p) => Expect<InvalidDataException>(() => download(s, p)), "/stable");
            Server(new[] { ok }, (s, p) =>
            {
                using (CancellationTokenSource cancel = new CancellationTokenSource())
                    Expect<OperationCanceledException>(() => Read(s, p, delegate { cancel.Cancel(); }, cancel.Token));
            }, "/stable");
            if (Package.ReleaseUri(new Uri("http://github.com")) || Package.ReleaseUri(new Uri("https://github.com.invalid"))
                || Package.ReleaseUri(new Uri("https://user@github.com")) || Package.ReleaseUri(new Uri("https://github.com:444"))
                || !Package.ReleaseUri(new Uri("https://release-assets.githubusercontent.com/asset")))
                throw new Exception("Unexpected production release URL policy");
        }

        private static void TestPendingCancellation()
        {
            TcpListener listener = new TcpListener(IPAddress.Loopback, 0);
            listener.Start();
            try
            {
                Uri address = new Uri("http://127.0.0.1:" + ((IPEndPoint)listener.LocalEndpoint).Port);
                using (CancellationTokenSource cancel = new CancellationTokenSource())
                {
                    Task transfer = Task.Run(() => Expect<OperationCanceledException>(() => Read(address, null, delegate { }, cancel.Token)));
                    Task<TcpClient> incoming = listener.AcceptTcpClientAsync();
                    if (!incoming.Wait(5000)) throw new Exception("No pending request to cancel");
                    using (incoming.Result)
                    {
                        // Keep the server connected without sending headers.
                        cancel.Cancel();
                        if (!transfer.Wait(5000)) throw new Exception("Cancel did not interrupt the pending HTTP request");
                    }
                }
                NoLeftovers();
            }
            finally { listener.Stop(); }
        }

        private static int Main(string[] args)
        {
            try
            {
                local = Path.Combine(args[0], "Barista.msi");
                stage = Directory.CreateDirectory(Path.Combine(args[0], "stage folder")).FullName;
                using (SHA256 sha = SHA256.Create()) hash = BitConverter.ToString(sha.ComputeHash(Data)).Replace("-", "");
                TestLocal();
                TestNetwork();
                TestPendingCancellation();
                Directory.Delete(stage);
                Console.WriteLine("Passed local, integrity, file lease, cancellation, HTTP and release-source tests.");
                return 0;
            }
            catch (Exception error) { Console.Error.WriteLine(error); return 1; }
        }
    }
}
