# Draws the build window's lettering into launcher\text. Only needed after changing a text.
#   powershell -ExecutionPolicy Bypass -File launcher\make-text.ps1 -Font "Rayman2-Bold.ttf"
# The font itself is not part of this repository.
param([Parameter(Mandatory = $true)][string]$Font)
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Drawing2D; using System.Drawing.Text;
public static class Letters {
    static PrivateFontCollection fonts = new PrivateFontCollection();
    public static void Load(string file) { fonts.AddFontFile(file); }
    static Color H(string s) { return ColorTranslator.FromHtml(s); }
    static GraphicsPath Shape(string text, float size) {
        var p = new GraphicsPath(); var ff = fonts.Families[0]; var style = ff.IsStyleAvailable(FontStyle.Regular) ? FontStyle.Regular : FontStyle.Bold;
        var f = new StringFormat(StringFormat.GenericTypographic); f.FormatFlags |= StringFormatFlags.MeasureTrailingSpaces; f.Alignment = StringAlignment.Center;
        var lines = text.Split('\n'); for (int i = 0; i < lines.Length; i++) p.AddString(lines[i], ff, (int)style, size, new PointF(0, i * size * 1.08f), f);
        return p;
    }
    static Graphics On(Bitmap b) { var g = Graphics.FromImage(b); g.SmoothingMode = SmoothingMode.AntiAlias; return g; }
    public static void Title(string text, float size, string file) {
        var paths = new GraphicsPath[text.Length]; float x = 0;
        for (int i = 0; i < text.Length; i++) {
            if (text[i] == ' ') { x += size * .34f; paths[i] = new GraphicsPath(); continue; }
            var p = Shape(text[i].ToString(), size * (i == 0 || text[i - 1] == ' ' ? 1.24f : 1f)); var r = p.GetBounds();
            using (var m = new Matrix()) { m.Translate(-r.X - r.Width / 2, -r.Y - r.Height / 2); p.Transform(m); }
            using (var m = new Matrix()) { m.Translate(x + r.Width / 2, (float)Math.Sin(i * 1.9) * size * .07f); m.Rotate((float)Math.Sin(i * 2.3 + .6) * 6f); p.Transform(m); }
            paths[i] = p; x += r.Width + size * .085f;
        }
        var all = new GraphicsPath(); foreach (var p in paths) if (p.PointCount > 0) all.AddPath(p, false);
        var b = all.GetBounds(); float edge = size * .24f + 3;
        using (var bmp = new Bitmap((int)(b.Width + edge * 2), (int)(b.Height + edge * 2 + 5))) {
            using (var g = On(bmp)) {
                g.TranslateTransform(edge - b.X, edge - b.Y);
                var w = new[] { .44f, .32f, .17f }; var c = new[] { "#1C0629", "#8E1F6E", "#3A0D12" };
                for (int k = 0; k < 3; k++) using (var n = new Pen(H(c[k]), size * w[k])) { n.LineJoin = LineJoin.Round; if (k == 0) g.TranslateTransform(0, 5); g.DrawPath(n, all); if (k == 0) g.TranslateTransform(0, -5); }
                foreach (var p in paths) {
                    if (p.PointCount == 0) continue; var r = p.GetBounds(); r.Inflate(2, 2);
                    using (var f = new LinearGradientBrush(r, Color.Black, Color.Black, 90f)) { var q = new ColorBlend(4); q.Colors = new[] { H("#FFF7B0"), H("#FFD024"), H("#F78A1D"), H("#C93A12") }; q.Positions = new[] { 0f, .4f, .75f, 1f }; f.InterpolationColors = q; g.FillPath(f, p); }
                }
            }
            bmp.Save(file);
        }
    }
    public static void Line(string text, float size, float outline, string fill, string edge, float maxWidth, string file) {
        var p = Shape(text, size); var b = p.GetBounds();
        if (b.Width > maxWidth) { p = Shape(text, size * maxWidth / b.Width); b = p.GetBounds(); }
        float e = outline / 2 + 2;
        using (var bmp = new Bitmap((int)(b.Width + e * 2) + 1, (int)(b.Height + e * 2) + 1)) {
            using (var g = On(bmp)) { g.TranslateTransform(e - b.X, e - b.Y); using (var n = new Pen(H(edge), outline)) { n.LineJoin = LineJoin.Round; g.DrawPath(n, p); } using (var f = new SolidBrush(H(fill))) g.FillPath(f, p); }
            bmp.Save(file);
        }
    }
}
'@
[Letters]::Load((Resolve-Path -LiteralPath $Font).ProviderPath)
$out = Join-Path $PSScriptRoot 'text'
New-Item -ItemType Directory -Force $out | Out-Null
function Name([string]$Text) { ($Text.ToLowerInvariant() -replace '[^a-z0-9]+', '-').Trim('-') }
[Letters]::Title('Build Rayman', 66, "$out\title.png")
foreach ($t in 'Build!', 'Build again', 'Stop', 'Play!', 'Choose') {
    $size = if ($t -eq 'Choose') { 25 } else { 38 }
    [Letters]::Line($t, $size, $size * 0.24, '#FFFFFF', '#1C0629', 300, "$out\button-$(Name $t).png")
    [Letters]::Line($t, $size, $size * 0.24, '#B79CC6', '#2C0B40', 300, "$out\button-$(Name $t)-off.png")
}
$launcher = [IO.File]::ReadAllText((Join-Path (Split-Path $PSScriptRoot) 'launcher.ps1'))
foreach ($m in [regex]::Matches($launcher, "Say '([^']+)'")) {
    $t = $m.Groups[1].Value
    [Letters]::Line($t.Replace(' / ', "`n"), 21, 5, '#FFF4E0', '#2C0B40', 690, "$out\say-$(Name $t).png")
}
