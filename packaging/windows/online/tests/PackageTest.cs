using System;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

namespace BaristaSetup
{
    internal static class PackageTest
    {
        private static readonly byte[] Data = Encoding.UTF8.GetBytes("Barista installer fixture");
        private static string hash, stage;

        private static void Expect<T>(Action action) where T : Exception
        {
            try { action(); } catch (T) { return; }
            throw new Exception("Expected " + typeof(T).Name);
        }

        private static Package Read(byte[] data, Action<string, long> progress, CancellationToken token)
        {
            using (MemoryStream input = new MemoryStream(data))
                return Package.Acquire(input, stage, Data.Length, hash, progress, token);
        }

        private static void NoLeftovers()
        {
            if (Directory.GetFileSystemEntries(stage).Length != 0) throw new Exception("Staging file was left behind");
        }

        private static int Main(string[] args)
        {
            try
            {
                stage = Directory.CreateDirectory(Path.Combine(args[0], "stage folder")).FullName;
                using (SHA256 sha = SHA256.Create()) hash = BitConverter.ToString(sha.ComputeHash(Data)).Replace("-", "");
                using (Package package = Read(Data, delegate { }, CancellationToken.None))
                {
                    if (File.ReadAllText(package.Path) != Encoding.UTF8.GetString(Data)) throw new Exception("Wrong staged content");
                    Expect<IOException>(() => File.OpenWrite(package.Path).Dispose());
                    Expect<IOException>(() => File.Delete(package.Path));
                    Expect<IOException>(() => Directory.Move(stage, stage + "-moved"));
                }
                NoLeftovers();
                Expect<InvalidDataException>(() => Package.Acquire(null, stage, Data.Length, hash, delegate { }, CancellationToken.None));
                foreach (int length in new[] { 0, Data.Length - 1, Data.Length, Data.Length + 1 })
                {
                    Expect<InvalidDataException>(() => Read(new byte[length], delegate { }, CancellationToken.None));
                    NoLeftovers();
                }
                foreach (string step in new[] { "Extracting Barista", "Verifying the installer" })
                {
                    using (CancellationTokenSource cancel = new CancellationTokenSource())
                        Expect<OperationCanceledException>(() => Read(Data, (phase, done) => { if (phase == step) cancel.Cancel(); }, cancel.Token));
                    NoLeftovers();
                }
                Directory.Delete(stage);
                Console.WriteLine("Passed extraction, integrity, file lease, cancellation and cleanup tests.");
                return 0;
            }
            catch (Exception error) { Console.Error.WriteLine(error); return 1; }
        }
    }
}
