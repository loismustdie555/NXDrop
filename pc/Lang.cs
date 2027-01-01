// NXDrop Saves for PC: languages. The same files as on the Switch (romfs/lang), packed into the program.
// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;

namespace NXDropPc {

public static class Lang {
    public static readonly string[][] All = { new[] { "en", "English" }, new[] { "de", "Deutsch" }, new[] { "es", "Espa\u00F1ol" }, new[] { "fr", "Fran\u00E7ais" }, new[] { "it", "Italiano" }, new[] { "nl", "Nederlands" }, new[] { "pt", "Portugu\u00EAs (Portugal)" },
        new[] { "pt-BR", "Portugu\u00EAs (Brasil)" }, new[] { "ru", "\u0420\u0443\u0441\u0441\u043A\u0438\u0439" }, new[] { "ja", "\u65E5\u672C\u8A9E" }, new[] { "ko", "\uD55C\uAD6D\uC5B4" }, new[] { "zh-Hans", "\u7B80\u4F53\u4E2D\u6587" }, new[] { "zh-Hant", "\u7E41\u9AD4\u4E2D\u6587" } };
    static Dictionary<string, string> words = new Dictionary<string, string>();
    public static string Code = "en";

    // "de-AT" -> "de", "zh-TW" -> "zh-Hant"; English if nothing fits
    public static string For(string s) {
        s = s ?? "";
        foreach (var l in All) if (string.Equals(l[0], s, StringComparison.OrdinalIgnoreCase)) return l[0];
        string x = s.ToLowerInvariant();
        if (x.StartsWith("zh")) return x == "zh-tw" || x == "zh-hk" || x == "zh-mo" || x.StartsWith("zh-hant") || x == "zh-cht" ? "zh-Hant" : "zh-Hans";
        string first = x.Split('-', '_')[0];
        foreach (var l in All) if (l[0] == first) return l[0];
        return "en";
    }
    public static void Set(string wanted) {
        Code = For(string.IsNullOrEmpty(wanted) ? CultureInfo.CurrentUICulture.Name : wanted);
        words = Read(Code);
        if (words.Count == 0) Code = "en";
    }
    public static Dictionary<string, string> Read(string code) {
        var r = new Dictionary<string, string>();
        if (code == "en") return r;
        using (var s = Assembly.GetExecutingAssembly().GetManifestResourceStream(code + ".json")) {
            if (s == null) return r;
            string t = new StreamReader(s, Encoding.UTF8).ReadToEnd(), key = null;
            for (int i = 0; i < t.Length; i++) {
                if (t[i] != '"') continue;
                var b = new StringBuilder();
                for (i++; i < t.Length && t[i] != '"'; i++) {
                    if (t[i] != '\\') { b.Append(t[i]); continue; }
                    i++;
                    b.Append(t[i] == 'n' ? '\n' : t[i] == 't' ? '\t' : t[i]);
                }
                if (key == null) key = b.ToString(); else { if (b.Length > 0) r[key] = b.ToString(); key = null; }
            }
        }
        return r;
    }
    static string Fill(string p, object[] v) {
        var o = new StringBuilder();
        int next = 0;
        for (int i = 0; i < p.Length; i++) {
            int end = p[i] == '{' ? p.IndexOf('}', i) : -1;
            if (end < 0 || end > i + 2) { o.Append(p[i]); continue; }
            int k = end == i + 1 ? next++ : p[i + 1] - '1';
            if (k >= 0 && k < v.Length) o.Append(v[k]);
            i = end;
        }
        return o.ToString();
    }
    public static string T(string english, params object[] v) { string w; return Fill(words.TryGetValue(english, out w) ? w : english, v); }
    static int Form(string l, long n) {
        if (l == "ja" || l == "ko" || l.StartsWith("zh")) return 0;
        if (l == "fr" || l == "pt-BR") return n < 2 ? 0 : 1;
        if (l == "ru") return n % 10 == 1 && n % 100 != 11 ? 0 : n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? 1 : 2;
        return n == 1 ? 0 : 1;
    }
    // The number is the first value.
    public static string N(string english, long n, params object[] v) {
        string w;
        bool have = words.TryGetValue(english, out w);
        var f = (have ? w : english).Split('|');
        return Fill(f[Math.Min(Form(have ? Code : "en", n), f.Length - 1)], new object[] { n }.Concat(v).ToArray());
    }
    // How a drive of NXDrop may be called, whatever language the Switch speaks.
    public static HashSet<string> Names(string english) { var r = new HashSet<string> { english }; foreach (var l in All) { string w; if (Read(l[0]).TryGetValue(english, out w)) r.Add(w); } return r; }
}

}
