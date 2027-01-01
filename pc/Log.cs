// NXDrop Saves for PC: notes for finding faults, and the window that says how to send them.
// %APPDATA%\NXDrop\logs: log.txt is this start, log-1.txt to log-4.txt the four before. Nothing is ever sent by itself.
// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Globalization;
using System.IO;
using System.Text.RegularExpressions;

namespace NXDropPc {

public static class Log {
    public const string Page = "https://github.com/Loismustdie555/NXDrop/issues/new/choose";
    public static string Folder;                    // null: nothing is written
    const long Most = 1 << 20;
    static readonly object gate = new object();
    static DateTime start;
    static string last;

    public static void Open(string appData) {
        start = DateTime.UtcNow;
        try {
            string d = Path.Combine(appData, "NXDrop", "logs");
            Directory.CreateDirectory(d);
            if (File.Exists(Path.Combine(d, "log.txt"))) {
                File.Delete(Path.Combine(d, "log-4.txt"));
                for (int i = 3; i >= 0; i--) { string from = Path.Combine(d, i == 0 ? "log.txt" : "log-" + i + ".txt"); if (File.Exists(from)) File.Move(from, Path.Combine(d, "log-" + (i + 1) + ".txt")); }
            }
            Folder = d;
        } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }
    // Who reads a log should not learn from it who sits at this PC or plays on that Switch.
    public static string Clean(string s) {
        s = Regex.Replace(s, @"([A-Za-z]:\\Users\\|/home/|/Users/)[^\\/\r\n]+", "$1user");
        return Regex.Replace(s, @", [^,\[\]\\/\r\n]*( \[[0-9A-Fa-f]{16}\])", ", user$1");
    }
    public static void Line(string s) {
        lock (gate) {
            if (Folder == null) return;
            try {
                string f = Path.Combine(Folder, "log.txt");
                if (File.Exists(f) && new FileInfo(f).Length > Most) return;
                File.AppendAllText(f, (DateTime.UtcNow - start).TotalSeconds.ToString("0.0", CultureInfo.InvariantCulture).PadLeft(8) + "  " + Clean(s).Replace("\r", "").Replace("\n", "\r\n          ") + "\r\n");
            } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
    }
    // For things that are looked at again and again: only when they have changed.
    public static void Changed(string s) { lock (gate) { if (s == last) return; last = s; } Line(s); }
    public static void Fault(string doing, Exception e) { Line("FAILED, " + doing + ": " + e); }
}

}
