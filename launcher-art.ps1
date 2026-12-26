# The build window's look: original art, drawn here. Nothing is taken from the game.
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Drawing2D;
public static class Art {
    static Color H(string s) { return ColorTranslator.FromHtml(s); }
    static Color A(int a, Color c) { return Color.FromArgb(a, c); }
    static Graphics On(Bitmap b) {
        var g = Graphics.FromImage(b); g.SmoothingMode = SmoothingMode.AntiAlias;
        g.InterpolationMode = InterpolationMode.HighQualityBicubic; return g;
    }
    static GraphicsPath Round(float x, float y, float w, float h, float r) {
        var p = new GraphicsPath(); float d = r * 2;
        p.AddArc(x, y, d, d, 180, 90); p.AddArc(x + w - d, y, d, d, 270, 90); p.AddArc(x + w - d, y + h - d, d, d, 0, 90); p.AddArc(x, y + h - d, d, d, 90, 90);
        p.CloseFigure(); return p;
    }

    public static void Orb(Graphics g, float x, float y, float r, bool on) {
        if (on) using (var p = new GraphicsPath()) {
            p.AddEllipse(x - r * 2, y - r * 2, r * 4, r * 4);
            using (var b = new PathGradientBrush(p)) { b.CenterColor = A(150, H("#54E3FF")); b.SurroundColors = new[] { A(0, H("#54E3FF")) }; g.FillPath(b, p); }
        }
        using (var p = new GraphicsPath()) {
            p.AddEllipse(x - r, y - r, r * 2, r * 2);
            using (var b = new PathGradientBrush(p)) {
                b.CenterPoint = new PointF(x - r * .3f, y - r * .35f);
                b.CenterColor = on ? H("#C8FBFF") : H("#7A5A92"); b.SurroundColors = new[] { on ? H("#1546D8") : H("#3A1C50") }; g.FillPath(b, p);
            }
            using (var n = new Pen(on ? H("#0A1C6B") : H("#1C0629"), Math.Max(1.5f, r * .14f))) g.DrawPath(n, p);
        }
        using (var b = new SolidBrush(A(on ? 235 : 60, Color.White))) g.FillEllipse(b, x - r * .55f, y - r * .62f, r * .5f, r * .36f);
        if (on) Spark(g, x + r * .75f, y - r * .8f, r * .55f);
    }
    static void Spark(Graphics g, float x, float y, float r) {
        var p = new PointF[8];
        for (int i = 0; i < 8; i++) { double a = i * Math.PI / 4; float q = i % 2 == 0 ? r : r * .22f; p[i] = new PointF(x + (float)Math.Cos(a) * q, y + (float)Math.Sin(a) * q); }
        g.FillPolygon(Brushes.White, p);
    }

    static void Leaf(Graphics g, float x, float y, float len, float wide, float angle, string dark, string light) {
        var s = g.Save(); g.TranslateTransform(x, y); g.RotateTransform(angle);
        using (var p = new GraphicsPath()) {
            p.AddBezier(0, 0, len * .25f, -wide, len * .7f, -wide * .9f, len, 0); p.AddBezier(len, 0, len * .7f, wide * .7f, len * .25f, wide * .8f, 0, 0);
            using (var b = new LinearGradientBrush(new RectangleF(-1, -wide, len + 2, wide * 2), H(light), H(dark), 90f)) g.FillPath(b, p);
            using (var n = new Pen(H("#12240F"), 3f)) g.DrawPath(n, p);
            using (var n = new Pen(A(150, H("#D9F58A")), 2.2f)) {
                g.DrawBezier(n, 4, 0, len * .35f, -wide * .12f, len * .7f, -wide * .1f, len - 8, 0);
                for (float t = .2f; t < .85f; t += .13f) { float w = wide * .55f * (float)Math.Sin(t * Math.PI); g.DrawLine(n, len * t, -2, len * t + w * .5f, -w); g.DrawLine(n, len * t, -2, len * t + w * .5f, w * .8f); }
            }
        }
        g.Restore(s);
    }
    static void Mushroom(Graphics g, float x, float y, float r, string cap, string capDark) {
        using (var n = new Pen(H("#2A0A1E"), 3f)) {
            using (var p = new GraphicsPath()) {
                p.AddBezier(x - r * .25f, y - r * .7f, x - r * .1f, y - r * .3f, x - r * .2f, y, x - r * .38f, y + 4); p.AddLine(x - r * .38f, y + 4, x + r * .38f, y + 4);
                p.AddBezier(x + r * .38f, y + 4, x + r * .2f, y, x + r * .1f, y - r * .3f, x + r * .25f, y - r * .7f); p.CloseFigure();
                using (var b = new LinearGradientBrush(new RectangleF(x - r, y - r, r * 2, r + 8), H("#FFF1C9"), H("#D9A45C"), 0f)) g.FillPath(b, p); g.DrawPath(n, p);
            }
            using (var p = new GraphicsPath()) {
                p.AddBezier(x - r, y - r * .6f, x - r * .95f, y - r * 1.75f, x + r * .95f, y - r * 1.75f, x + r, y - r * .6f); p.AddBezier(x + r, y - r * .6f, x + r * .4f, y - r * .35f, x - r * .4f, y - r * .35f, x - r, y - r * .6f); p.CloseFigure();
                using (var b = new LinearGradientBrush(new RectangleF(x - r, y - r * 1.8f, r * 2, r * 1.5f), H(cap), H(capDark), 90f)) g.FillPath(b, p); g.DrawPath(n, p);
            }
            using (var b = new SolidBrush(H("#FFF1C9"))) { g.FillEllipse(b, x - r * .6f, y - r * 1.05f, r * .36f, r * .28f); g.FillEllipse(b, x - r * .1f, y - r * 1.35f, r * .4f, r * .28f); g.FillEllipse(b, x + r * .42f, y - r * .98f, r * .3f, r * .24f); }
        }
    }
    static void Flower(Graphics g, float x, float y, float r) {
        using (var n = new Pen(H("#7A1850"), 1.6f)) for (int i = 0; i < 5; i++) {
            var s = g.Save(); g.TranslateTransform(x, y); g.RotateTransform(i * 72 - 90);
            using (var b = new SolidBrush(H("#FF8AC8"))) g.FillEllipse(b, r * .15f, -r * .42f, r, r * .84f); g.DrawEllipse(n, r * .15f, -r * .42f, r, r * .84f); g.Restore(s);
        }
        using (var b = new SolidBrush(H("#FFD24A"))) g.FillEllipse(b, x - r * .38f, y - r * .38f, r * .76f, r * .76f);
    }
    static void Hill(Graphics g, int w, int h, float y, float swing, double phase, string top, string bottom, Pen edge) {
        using (var p = new GraphicsPath()) {
            var q = new PointF[w / 20 + 2];
            for (int i = 0; i < q.Length; i++) q[i] = new PointF(i * 20 - 5, y + (float)(Math.Sin(i * .16 + phase) * swing + Math.Sin(i * .37 + phase * 2) * swing * .4));
            p.AddCurve(q); p.AddLine(q[q.Length - 1], new PointF(w + 20, h + 5)); p.AddLine(w + 20, h + 5, -5, h + 5); p.CloseFigure();
            using (var b = new LinearGradientBrush(new RectangleF(0, y - swing * 2, w, h - y + swing * 2 + 6), H(top), H(bottom), 90f)) g.FillPath(b, p);
            if (edge != null) g.DrawCurve(edge, q);
        }
    }

    // A dark hollow with a woven vine around it, for the text boxes.
    static void Frame(Graphics g, float x, float y, float w, float h, float r) {
        using (var p = Round(x, y, w, h, r)) {
            using (var b = new SolidBrush(H("#1C0629"))) g.FillPath(b, p);
            using (var n = new Pen(H("#12240F"), 9f)) g.DrawPath(n, p);
            using (var n = new Pen(H("#4F9A2B"), 5.5f)) g.DrawPath(n, p);
            using (var n = new Pen(H("#A8DE4E"), 1.8f)) { n.DashPattern = new[] { 7f, 4f }; g.DrawPath(n, p); }
        }
    }

    public static Bitmap Background(int w, int h, Rectangle disc, Rectangle log, string title) {
        var bmp = new Bitmap(w, h);
        using (var g = On(bmp)) {
            using (var b = new LinearGradientBrush(new Rectangle(0, 0, w, h), H("#3B0F63"), H("#B5418F"), 90f)) g.FillRectangle(b, 0, 0, w, h);
            float cx = w / 2f, cy = 74;
            using (var b = new SolidBrush(A(34, H("#FFD9F2")))) for (int i = 0; i < 18; i++) g.FillPie(b, cx - w, cy - w, w * 2, w * 2, i * 20, 10);
            using (var p = new GraphicsPath()) { p.AddEllipse(cx - 360, cy - 190, 720, 380); using (var b = new PathGradientBrush(p)) { b.CenterColor = A(190, H("#FF9BD8")); b.SurroundColors = new[] { A(0, H("#FF9BD8")) }; g.FillPath(b, p); } }
            Hill(g, w, h, h - 170, 26, 1.2, "#7A3C9E", "#3E1460", null);
            Hill(g, w, h, h - 112, 18, 4.0, "#2E7D6B", "#0F3A3E", null);
            using (var n = new Pen(H("#12240F"), 4f)) Hill(g, w, h, h - 56, 9, 2.4, "#8BD33C", "#1E5A1C", n);
            var rnd = new Random(7);
            for (int i = 0; i < 70; i++) { float x = i * w / 70f, y = h - 52 + rnd.Next(-6, 8), t = rnd.Next(10, 22); g.FillPolygon(new SolidBrush(i % 3 == 0 ? H("#B9EE5A") : H("#5DB52F")), new[] { new PointF(x - 4, y + 8), new PointF(x + rnd.Next(-6, 7), y - t), new PointF(x + 5, y + 8) }); }
            Leaf(g, -20, 60, 150, 34, -48, "#1F6B2A", "#74C83A"); Leaf(g, -26, 92, 165, 36, -14, "#17572B", "#5DB52F"); Leaf(g, -20, 20, 130, 28, 6, "#2A7F2E", "#9BDD48");
            Leaf(g, w + 20, 60, 150, 34, 228, "#1F6B2A", "#74C83A"); Leaf(g, w + 26, 92, 165, 36, 194, "#17572B", "#5DB52F"); Leaf(g, w + 20, 20, 130, 28, 174, "#2A7F2E", "#9BDD48");
            Mushroom(g, 66, h - 24, 34, "#FF6A5A", "#A3122E"); Mushroom(g, 118, h - 18, 20, "#FFB347", "#C2571A"); Mushroom(g, w - 74, h - 22, 32, "#C77BFF", "#5A1C96"); Mushroom(g, w - 126, h - 16, 18, "#FF8AC8", "#A8256E");
            Flower(g, 184, h - 26, 11); Flower(g, 214, h - 17, 8); Flower(g, w - 190, h - 24, 11); Flower(g, w - 222, h - 15, 8);
            Orb(g, 172, 34, 10, true); Orb(g, w - 172, 30, 12, true); Orb(g, 142, 112, 7, true); Orb(g, w - 140, 114, 8, true);
            Frame(g, disc.X, disc.Y, disc.Width, disc.Height, 14); Frame(g, log.X, log.Y, log.Width, log.Height, 16);
            using (var t = Image.FromFile(title)) g.DrawImage(t, new Rectangle((w - t.Width) / 2, 66 - t.Height / 2, t.Width, t.Height));
        }
        return bmp;
    }

    public static Bitmap Button(Bitmap back, Rectangle at, string lettering, string light, string dark, int state) { // 0 ready, 1 under the pointer, 2 pressed, 3 off
        var bmp = new Bitmap(at.Width, at.Height);
        using (var g = On(bmp)) {
            g.DrawImage(back, new Rectangle(0, 0, at.Width, at.Height), at, GraphicsUnit.Pixel);
            if (state == 3) { light = "#8A6A9C"; dark = "#4A2A60"; }
            float drop = state == 2 ? 3 : 0, w = at.Width - 8, h = at.Height - 12;
            using (var p = Round(4, 9, w, h, h / 2.4f)) using (var b = new SolidBrush(H("#1C0629"))) g.FillPath(b, p);
            using (var p = Round(4, 4 + drop, w, h, h / 2.4f)) {
                using (var b = new LinearGradientBrush(new RectangleF(0, 2, at.Width, h + 6), H(light), H(dark), 90f)) g.FillPath(b, p);
                if (state == 1) using (var b = new SolidBrush(A(55, Color.White))) g.FillPath(b, p);
                using (var n = new Pen(H("#1C0629"), 3.4f)) g.DrawPath(n, p);
            }
            using (var p = Round(16, 8 + drop, w - 24, h * .34f, h * .16f)) using (var b = new SolidBrush(A(state == 3 ? 30 : 105, Color.White))) g.FillPath(b, p);
            using (var t = Image.FromFile(lettering)) g.DrawImage(t, new Rectangle((at.Width - t.Width) / 2, (int)(4 + h / 2 + drop - t.Height / 2f), t.Width, t.Height));
        }
        return bmp;
    }

    // A vine of orbs that light up from left to right; value below 0 is a running light.
    public static Bitmap Progress(Bitmap back, Rectangle at, int value, int tick) {
        var bmp = new Bitmap(at.Width, at.Height); const int N = 16;
        using (var g = On(bmp)) {
            g.DrawImage(back, new Rectangle(0, 0, at.Width, at.Height), at, GraphicsUnit.Pixel);
            var q = new PointF[N]; for (int i = 0; i < N; i++) q[i] = new PointF(22 + i * (at.Width - 44f) / (N - 1), at.Height / 2f + (float)Math.Sin(i * 1.1) * 6);
            using (var n = new Pen(H("#12240F"), 9f)) g.DrawCurve(n, q); using (var n = new Pen(H("#5DB52F"), 5f)) g.DrawCurve(n, q);
            for (int i = 0; i < N - 1; i++) { float x = (q[i].X + q[i + 1].X) / 2, y = (q[i].Y + q[i + 1].Y) / 2; var s = g.Save(); g.TranslateTransform(x, y); g.RotateTransform(i % 2 == 0 ? -55 : 55); using (var b = new SolidBrush(H("#8BD33C"))) g.FillEllipse(b, 0, -4, 15, 8); using (var n = new Pen(H("#12240F"), 1.4f)) g.DrawEllipse(n, 0, -4, 15, 8); g.Restore(s); }
            for (int i = 0; i < N; i++) { bool on = value < 0 ? ((tick + N * 3 - i) % N) < 3 : value * N >= (i + 1) * 100 || (value > 0 && i == 0); Orb(g, q[i].X, q[i].Y, 10.5f, on); }
        }
        return bmp;
    }
}
'@
