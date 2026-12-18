using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

// Strict JSON reader for replay comparisons. Values are represented by type
// and canonical value at JSON Pointer paths. Object order is insignificant.
public sealed class ReplayJson
{
    private readonly string source;
    private int position;
    private readonly Dictionary<string, string> fields = new Dictionary<string, string>(StringComparer.Ordinal);
    private readonly HashSet<string> ignored;

    private ReplayJson(string source, string[] ignoredPaths)
    {
        this.source = source;
        ignored = new HashSet<string>(ignoredPaths ?? new string[0], StringComparer.Ordinal);
    }

    public static Dictionary<string, string> Read(string source, string[] ignoredPaths)
    {
        var reader = new ReplayJson(source, ignoredPaths);
        reader.Value("", 0);
        reader.Space();
        if (reader.position != source.Length) throw new FormatException("Trailing JSON input.");
        return reader.fields;
    }

    public static string Subtree(Dictionary<string, string> fields, string path)
    {
        var keys = new List<string>();
        foreach (string key in fields.Keys)
            if (string.Equals(key, path, StringComparison.Ordinal) || key.StartsWith(path + "/", StringComparison.Ordinal))
                keys.Add(key);
        keys.Sort(StringComparer.Ordinal);
        var result = new StringBuilder();
        foreach (string key in keys)
        {
            string relative = key.Substring(path.Length);
            string value = fields[key];
            result.Append(relative.Length.ToString(CultureInfo.InvariantCulture)).Append(':').Append(relative)
                .Append(value.Length.ToString(CultureInfo.InvariantCulture)).Append(':').Append(value);
        }
        return result.ToString();
    }

    private char Peek { get { return position < source.Length ? source[position] : '\0'; } }
    private void Space()
    {
        while (Peek == ' ' || Peek == '\t' || Peek == '\r' || Peek == '\n') ++position;
    }
    private bool Take(char c)
    {
        if (Peek != c) return false;
        ++position;
        return true;
    }
    private void Require(char c)
    {
        if (!Take(c)) throw new FormatException("Invalid JSON syntax.");
    }
    private void Literal(string value)
    {
        foreach (char c in value) Require(c);
    }
    private static bool Digit(char c) { return c >= '0' && c <= '9'; }
    private string ReadString()
    {
        Require('"');
        var result = new StringBuilder();
        while (position < source.Length)
        {
            char c = source[position++];
            if (c == '"')
            {
                string value = result.ToString();
                for (int i = 0; i < value.Length; ++i)
                {
                    if (char.IsHighSurrogate(value[i]))
                    {
                        if (++i == value.Length || !char.IsLowSurrogate(value[i]))
                            throw new FormatException("Invalid Unicode surrogate.");
                    }
                    else if (char.IsLowSurrogate(value[i])) throw new FormatException("Invalid Unicode surrogate.");
                }
                return value;
            }
            if (c < 32) throw new FormatException("Invalid JSON string.");
            if (c != '\\') { result.Append(c); continue; }
            if (position == source.Length) throw new FormatException("Invalid JSON escape.");
            c = source[position++];
            switch (c)
            {
                case '"': case '\\': case '/': result.Append(c); break;
                case 'b': result.Append('\b'); break;
                case 'f': result.Append('\f'); break;
                case 'n': result.Append('\n'); break;
                case 'r': result.Append('\r'); break;
                case 't': result.Append('\t'); break;
                case 'u':
                    if (source.Length - position < 4) throw new FormatException("Invalid Unicode escape.");
                    int code;
                    if (!int.TryParse(source.Substring(position, 4), NumberStyles.AllowHexSpecifier,
                        CultureInfo.InvariantCulture, out code)) throw new FormatException("Invalid Unicode escape.");
                    position += 4;
                    result.Append((char)code);
                    break;
                default: throw new FormatException("Invalid JSON escape.");
            }
        }
        throw new FormatException("Unterminated JSON string.");
    }
    private string Number()
    {
        int start = position;
        bool negative = Take('-');
        int integerStart = position;
        if (!Take('0'))
        {
            if (!Digit(Peek)) throw new FormatException("Invalid JSON number.");
            while (Digit(Peek)) ++position;
        }
        string digits = source.Substring(integerStart, position - integerStart);
        int fractionLength = 0;
        if (Take('.'))
        {
            int fraction = position;
            while (Digit(Peek)) ++position;
            fractionLength = position - fraction;
            if (fractionLength == 0) throw new FormatException("Invalid JSON fraction.");
            digits += source.Substring(fraction, fractionLength);
        }
        long exponent = 0;
        if (Take('e') || Take('E'))
        {
            int exponentStart = position;
            if (!Take('+')) Take('-');
            int digitStart = position;
            while (Digit(Peek)) ++position;
            if (position == digitStart || position - digitStart > 9) throw new FormatException("Invalid JSON exponent.");
            exponent = long.Parse(source.Substring(exponentStart, position - exponentStart), CultureInfo.InvariantCulture);
        }
        digits = digits.TrimStart('0');
        if (digits.Length == 0) return "number:0";
        int trimmed = digits.Length - digits.TrimEnd('0').Length;
        digits = digits.TrimEnd('0');
        exponent += trimmed - fractionLength;
        return "number:" + (negative ? "-" : "") + digits + "e" + exponent.ToString(CultureInfo.InvariantCulture);
    }
    private void Value(string path, int depth, bool parentRecorded = true)
    {
        if (depth > 128) throw new FormatException("JSON nesting exceeds 128 levels.");
        Space();
        bool record = parentRecorded && !ignored.Contains(path);
        if (Take('{'))
        {
            if (record) fields[path] = "object";
            var keys = new HashSet<string>(StringComparer.Ordinal);
            Space();
            if (Take('}')) return;
            do
            {
                Space();
                string key = ReadString();
                if (!keys.Add(key)) throw new FormatException("Duplicate JSON key.");
                Space(); Require(':');
                Value(path + "/" + key.Replace("~", "~0").Replace("/", "~1"), depth + 1, record);
                Space();
            } while (Take(','));
            Require('}');
        }
        else if (Take('['))
        {
            if (record) fields[path] = "array";
            Space();
            if (Take(']')) return;
            int index = 0;
            do
            {
                Value(path + "/" + (index++).ToString(CultureInfo.InvariantCulture), depth + 1, record);
                Space();
            } while (Take(','));
            Require(']');
        }
        else
        {
            string value;
            if (Peek == '"') value = "string:" + ReadString();
            else if (Peek == 't') { Literal("true"); value = "boolean:true"; }
            else if (Peek == 'f') { Literal("false"); value = "boolean:false"; }
            else if (Peek == 'n') { Literal("null"); value = "null"; }
            else value = Number();
            if (record) fields[path] = value;
        }
    }
}
