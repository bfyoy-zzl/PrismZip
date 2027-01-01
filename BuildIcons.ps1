param(
    [string]$AppIconSource = "",
    [string]$BlankDocSource = "",
    [string]$ZipDocSource = "",
    [switch]$ColorCodedBadges
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$AssetsDir = Join-Path $Root "Assets"
$FileIconsDir = Join-Path $AssetsDir "FileIcons"
New-Item -ItemType Directory -Path $AssetsDir -Force | Out-Null
New-Item -ItemType Directory -Path $FileIconsDir -Force | Out-Null

Add-Type -AssemblyName System.Drawing

Add-Type -ReferencedAssemblies System.Drawing @"
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.IO;
using System.Runtime.InteropServices;

public static class PrismIconBuilder
{
    public static Bitmap LoadAs32bpp(string path)
    {
        using (var src = new Bitmap(path))
        {
            var bmp = new Bitmap(src.Width, src.Height, PixelFormat.Format32bppArgb);
            using (var g = Graphics.FromImage(bmp))
            {
                g.CompositingMode = CompositingMode.SourceCopy;
                g.DrawImage(src, 0, 0, src.Width, src.Height);
            }
            return bmp;
        }
    }

    private static bool CornersAreTransparent(Bitmap bmp)
    {
        int w = bmp.Width, h = bmp.Height;
        int[] xs = { 2, w - 3, 2, w - 3 };
        int[] ys = { 2, 2, h - 3, h - 3 };
        int transparentCount = 0;
        for (int i = 0; i < 4; i++)
        {
            if (bmp.GetPixel(xs[i], ys[i]).A < 128) transparentCount++;
        }
        return transparentCount >= 3;
    }

    private static bool CornersAreBlack(Bitmap bmp)
    {
        int w = bmp.Width, h = bmp.Height;
        int[] xs = { 2, w - 3, 2, w - 3 };
        int[] ys = { 2, 2, h - 3, h - 3 };
        int darkCount = 0;
        for (int i = 0; i < 4; i++)
        {
            var c = bmp.GetPixel(xs[i], ys[i]);
            if (c.A > 200 && c.R < 24 && c.G < 24 && c.B < 24) darkCount++;
        }
        return darkCount >= 3;
    }

    // Flood-fill remove connected white background from outer border (only if PNG lost alpha)
    private static void RemoveWhiteOuterBackground(Bitmap bmp)
    {
        int w = bmp.Width, h = bmp.Height;
        var rect = new Rectangle(0, 0, w, h);
        var data = bmp.LockBits(rect, ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        int stride = data.Stride;
        byte[] buf = new byte[stride * h];
        Marshal.Copy(data.Scan0, buf, 0, buf.Length);

        bool[] visited = new bool[w * h];
        var q = new Queue<int>();
        Action<int, int> trySeed = (x, y) =>
        {
            int idx = y * w + x;
            if (visited[idx]) return;
            int o = y * stride + x * 4;
            byte b = buf[o], g = buf[o + 1], r = buf[o + 2], a = buf[o + 3];
            if (a < 20 || (r >= 244 && g >= 244 && b >= 244))
            {
                visited[idx] = true;
                q.Enqueue(idx);
            }
        };
        for (int x = 0; x < w; x++) { trySeed(x, 0); trySeed(x, h - 1); }
        for (int y = 0; y < h; y++) { trySeed(0, y); trySeed(w - 1, y); }

        int[] dx = { 1, -1, 0, 0 };
        int[] dy = { 0, 0, 1, -1 };
        while (q.Count > 0)
        {
            int cur = q.Dequeue();
            int cx = cur % w, cy = cur / w;
            int o = cy * stride + cx * 4;
            buf[o + 3] = 0;
            for (int d = 0; d < 4; d++)
            {
                int nx = cx + dx[d], ny = cy + dy[d];
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) continue;
                int nidx = ny * w + nx;
                if (visited[nidx]) continue;
                int no = ny * stride + nx * 4;
                byte nb = buf[no], ng = buf[no + 1], nr = buf[no + 2], na = buf[no + 3];
                int minC = Math.Min(nr, Math.Min(ng, nb));
                int maxC = Math.Max(nr, Math.Max(ng, nb));
                if (na < 20 || (minC >= 238 && (maxC - minC) <= 12))
                {
                    visited[nidx] = true;
                    q.Enqueue(nidx);
                }
            }
        }
        Marshal.Copy(buf, 0, data.Scan0, buf.Length);
        bmp.UnlockBits(data);
    }

    // Build zero-black-fringe transparent 512x512 App Icon
    public static Bitmap BuildAppIconMaster(string srcPath, int outSize)
    {
        using (var src = LoadAs32bpp(srcPath))
        {
            if (CornersAreTransparent(src))
            {
                return TrimAndFitSquare(src, outSize, 0.94f);
            }

            if (CornersAreBlack(src))
            {
                int w = src.Width, h = src.Height;
                var rect = new Rectangle(0, 0, w, h);
                var data = src.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
                int stride = data.Stride;
                byte[] buf = new byte[stride * h];
                Marshal.Copy(data.Scan0, buf, 0, buf.Length);
                src.UnlockBits(data);

                // Find tight bounding box of the bright glass body (avoiding faint outer dark glow)
                int minX = w, minY = h, maxX = 0, maxY = 0;
                for (int y = 0; y < h; y++)
                {
                    int row = y * stride;
                    for (int x = 0; x < w; x++)
                    {
                        int o = row + x * 4;
                        int b = buf[o], g = buf[o + 1], r = buf[o + 2];
                        int lum = (r * 30 + g * 59 + b * 11) / 100;
                        if (lum >= 65)
                        {
                            if (x < minX) minX = x;
                            if (x > maxX) maxX = x;
                            if (y < minY) minY = y;
                            if (y > maxY) maxY = y;
                        }
                    }
                }
                // Slightly inset by 2px on each side to eliminate any black JPG edge halo
                int inset = Math.Max(2, (maxX - minX) / 400);
                minX = Math.Min(w - 1, minX + inset);
                minY = Math.Min(h - 1, minY + inset);
                maxX = Math.Max(minX + 1, maxX - inset);
                maxY = Math.Max(minY + 1, maxY - inset);
                int bw = maxX - minX + 1, bh = maxY - minY + 1;
                int side = Math.Max(bw, bh);
                int cx = (minX + maxX) / 2, cy = (minY + maxY) / 2;
                int cropX = Math.Max(0, cx - side / 2);
                int cropY = Math.Max(0, cy - side / 2);
                if (cropX + side > w) side = w - cropX;
                if (cropY + side > h) side = h - cropY;

                int targetInner = (int)Math.Round(outSize * 0.94);
                int pad = (outSize - targetInner) / 2;

                var cropped = new Bitmap(targetInner, targetInner, PixelFormat.Format32bppArgb);
                using (var g = Graphics.FromImage(cropped))
                {
                    g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    g.SmoothingMode = SmoothingMode.HighQuality;
                    g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    g.DrawImage(src, new Rectangle(0, 0, targetInner, targetInner),
                        new Rectangle(cropX, cropY, side, side), GraphicsUnit.Pixel);
                }

                // Apply ultra-smooth anti-aliased squircle alpha mask (n = 4.6 matches Apple/LiquidGlass squircle)
                var cRect = new Rectangle(0, 0, targetInner, targetInner);
                var cData = cropped.LockBits(cRect, ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
                int cStride = cData.Stride;
                byte[] cBuf = new byte[cStride * targetInner];
                Marshal.Copy(cData.Scan0, cBuf, 0, cBuf.Length);

                double half = (targetInner - 1) * 0.5;
                double rad = half - 1.0;
                const double n = 4.6;
                for (int y = 0; y < targetInner; y++)
                {
                    double dy = Math.Abs(y - half) / rad;
                    double dyn = Math.Pow(dy, n);
                    int row = y * cStride;
                    for (int x = 0; x < targetInner; x++)
                    {
                        double dx = Math.Abs(x - half) / rad;
                        double dist = Math.Pow(Math.Pow(dx, n) + dyn, 1.0 / n);
                        // Smooth 1.5px anti-aliased edge
                        double edge = (1.0 - dist) * rad;
                        double alpha;
                        if (edge >= 0.8) alpha = 1.0;
                        else if (edge <= -0.8) alpha = 0.0;
                        else alpha = (edge + 0.8) / 1.6;

                        int o = row + x * 4;
                        // Also drop residual near-black pixels near the outer corner bevel
                        int lum = (cBuf[o + 2] * 30 + cBuf[o + 1] * 59 + cBuf[o] * 11) / 100;
                        if (edge < 4.0 && lum < 25)
                        {
                            alpha = Math.Min(alpha, lum / 25.0);
                        }
                        cBuf[o + 3] = (byte)Math.Round(cBuf[o + 3] * alpha);
                    }
                }
                Marshal.Copy(cBuf, 0, cData.Scan0, cBuf.Length);
                cropped.UnlockBits(cData);

                var finalBmp = new Bitmap(outSize, outSize, PixelFormat.Format32bppArgb);
                using (var g = Graphics.FromImage(finalBmp))
                {
                    g.Clear(Color.Transparent);
                    g.DrawImage(cropped, pad, pad, targetInner, targetInner);
                }
                cropped.Dispose();
                return finalBmp;
            }

            RemoveWhiteOuterBackground(src);
            return TrimAndFitSquare(src, outSize, 0.94f);
        }
    }

    public static Bitmap PrepareTransparentDocMaster(string srcPath, int outSize)
    {
        using (var src = LoadAs32bpp(srcPath))
        {
            if (!CornersAreTransparent(src))
            {
                RemoveWhiteOuterBackground(src);
            }
            return TrimAndFitSquare(src, outSize, 0.94f);
        }
    }

    public static Bitmap TrimAndFitSquare(Bitmap src, int outSize, float fillRatio)
    {
        int w = src.Width, h = src.Height;
        var rect = new Rectangle(0, 0, w, h);
        var data = src.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        int stride = data.Stride;
        byte[] buf = new byte[stride * h];
        Marshal.Copy(data.Scan0, buf, 0, buf.Length);
        src.UnlockBits(data);

        int minX = w, minY = h, maxX = 0, maxY = 0;
        for (int y = 0; y < h; y++)
        {
            int row = y * stride;
            for (int x = 0; x < w; x++)
            {
                if (buf[row + x * 4 + 3] > 10)
                {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
        }
        if (maxX <= minX || maxY <= minY)
        {
            minX = 0; minY = 0; maxX = w - 1; maxY = h - 1;
        }
        int cw = maxX - minX + 1, ch = maxY - minY + 1;
        float scale = (outSize * fillRatio) / Math.Max(cw, ch);
        int dw = (int)Math.Round(cw * scale);
        int dh = (int)Math.Round(ch * scale);
        int dx = (outSize - dw) / 2;
        int dy = (outSize - dh) / 2;

        var dst = new Bitmap(outSize, outSize, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(dst))
        {
            g.Clear(Color.Transparent);
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.SmoothingMode = SmoothingMode.HighQuality;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.DrawImage(src, new Rectangle(dx, dy, dw, dh),
                new Rectangle(minX, minY, cw, ch), GraphicsUnit.Pixel);
        }
        return dst;
    }

    // Locate the lower blue glass pill capsule on the blank document master
    // Uses largest 4-connected blue component so prismatic glass border edges are ignored.
    public static RectangleF DetectBadgeRect(Bitmap docMaster)
    {
        int w = docMaster.Width, h = docMaster.Height;
        var rect = new Rectangle(0, 0, w, h);
        var data = docMaster.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        int stride = data.Stride;
        byte[] buf = new byte[stride * h];
        Marshal.Copy(data.Scan0, buf, 0, buf.Length);
        docMaster.UnlockBits(data);

        int yStart = h / 2;
        bool[] mask = new bool[w * h];
        for (int y = yStart; y < h; y++)
        {
            int row = y * stride;
            int idxRow = y * w;
            for (int x = 0; x < w; x++)
            {
                int o = row + x * 4;
                int b = buf[o], g = buf[o + 1], r = buf[o + 2], a = buf[o + 3];
                if (a > 180 && (b - r) > 75 && b > 145)
                {
                    mask[idxRow + x] = true;
                }
            }
        }

        bool[] visited = new bool[w * h];
        var q = new Queue<int>();
        int bestCount = 0;
        int bestMinX = w, bestMinY = h, bestMaxX = 0, bestMaxY = 0;
        int[] dx = { 1, -1, 0, 0 };
        int[] dy = { 0, 0, 1, -1 };

        for (int y = yStart; y < h; y++)
        {
            int idxRow = y * w;
            for (int x = 0; x < w; x++)
            {
                int start = idxRow + x;
                if (!mask[start] || visited[start]) continue;

                visited[start] = true;
                q.Enqueue(start);
                int count = 0;
                int cMinX = x, cMaxX = x, cMinY = y, cMaxY = y;

                while (q.Count > 0)
                {
                    int cur = q.Dequeue();
                    int cx = cur % w, cy = cur / w;
                    count++;
                    if (cx < cMinX) cMinX = cx;
                    if (cx > cMaxX) cMaxX = cx;
                    if (cy < cMinY) cMinY = cy;
                    if (cy > cMaxY) cMaxY = cy;

                    for (int d = 0; d < 4; d++)
                    {
                        int nx = cx + dx[d], ny = cy + dy[d];
                        if (nx < 0 || nx >= w || ny < yStart || ny >= h) continue;
                        int nidx = ny * w + nx;
                        if (mask[nidx] && !visited[nidx])
                        {
                            visited[nidx] = true;
                            q.Enqueue(nidx);
                        }
                    }
                }

                if (count > bestCount)
                {
                    bestCount = count;
                    bestMinX = cMinX;
                    bestMinY = cMinY;
                    bestMaxX = cMaxX;
                    bestMaxY = cMaxY;
                }
            }
        }

        if (bestCount < (w * h) / 40 || bestMaxX <= bestMinX || bestMaxY <= bestMinY)
        {
            return new RectangleF(w * 0.24f, h * 0.67f, w * 0.52f, h * 0.20f);
        }
        return new RectangleF(bestMinX, bestMinY, bestMaxX - bestMinX + 1, bestMaxY - bestMinY + 1);
    }

    // Optional subtle hue shift restricted ONLY to the blue capsule region
    private static void ShiftBadgeHue(Bitmap bmp, RectangleF badgeRect, float hueShiftDeg)
    {
        if (Math.Abs(hueShiftDeg) < 1.0f) return;
        int w = bmp.Width, h = bmp.Height;
        int x0 = Math.Max(0, (int)badgeRect.Left - 8);
        int y0 = Math.Max(0, (int)badgeRect.Top - 8);
        int x1 = Math.Min(w - 1, (int)badgeRect.Right + 8);
        int y1 = Math.Min(h - 1, (int)badgeRect.Bottom + 8);

        var rect = new Rectangle(0, 0, w, h);
        var data = bmp.LockBits(rect, ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        int stride = data.Stride;
        byte[] buf = new byte[stride * h];
        Marshal.Copy(data.Scan0, buf, 0, buf.Length);

        for (int y = y0; y <= y1; y++)
        {
            int row = y * stride;
            for (int x = x0; x <= x1; x++)
            {
                int o = row + x * 4;
                float b = buf[o] / 255f, g = buf[o + 1] / 255f, r = buf[o + 2] / 255f;
                byte a = buf[o + 3];
                if (a < 20) continue;
                float max = Math.Max(r, Math.Max(g, b));
                float min = Math.Min(r, Math.Min(g, b));
                float d = max - min;
                if (d < 0.14f) continue; // preserve white specular highlights & neutral glass

                float hue;
                if (max == r) hue = 60f * (((g - b) / d) % 6f);
                else if (max == g) hue = 60f * (((b - r) / d) + 2f);
                else hue = 60f * (((r - g) / d) + 4f);
                if (hue < 0) hue += 360f;
                // Only shift the azure-blue pill tones (~185..245 deg)
                if (hue < 175f || hue > 255f) continue;

                float l = (max + min) * 0.5f;
                float s = d / (1f - Math.Abs(2f * l - 1f));
                float nh = (hue + hueShiftDeg + 360f) % 360f;

                float c = (1f - Math.Abs(2f * l - 1f)) * s;
                float xVal = c * (1f - Math.Abs((nh / 60f) % 2f - 1f));
                float m = l - c * 0.5f;
                float nr = 0, ng = 0, nb = 0;
                if (nh < 60f) { nr = c; ng = xVal; nb = 0; }
                else if (nh < 120f) { nr = xVal; ng = c; nb = 0; }
                else if (nh < 180f) { nr = 0; ng = c; nb = xVal; }
                else if (nh < 240f) { nr = 0; ng = xVal; nb = c; }
                else if (nh < 300f) { nr = xVal; ng = 0; nb = c; }
                else { nr = c; ng = 0; nb = xVal; }

                buf[o + 2] = (byte)Math.Max(0, Math.Min(255, Math.Round((nr + m) * 255f)));
                buf[o + 1] = (byte)Math.Max(0, Math.Min(255, Math.Round((ng + m) * 255f)));
                buf[o + 0] = (byte)Math.Max(0, Math.Min(255, Math.Round((nb + m) * 255f)));
            }
        }
        Marshal.Copy(buf, 0, data.Scan0, buf.Length);
        bmp.UnlockBits(data);
    }

    public static Bitmap StampFormatLabel(Bitmap blankDocMaster, RectangleF badgeRect, string label, float hueShiftDeg)
    {
        var bmp = (Bitmap)blankDocMaster.Clone();
        if (Math.Abs(hueShiftDeg) >= 1.0f)
        {
            ShiftBadgeHue(bmp, badgeRect, hueShiftDeg);
        }
        if (string.IsNullOrEmpty(label)) return bmp;

        using (var g = Graphics.FromImage(bmp))
        {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;

            // Choose bold geometric font matching the ZIP reference (exact ink-height scaling)
            string fontName = "Segoe UI";
            float targetInkH = badgeRect.Height * 0.56f;
            float maxInkW = badgeRect.Width * 0.66f;

            using (var family = new FontFamily(fontName))
            using (var sf = new StringFormat(StringFormat.GenericTypographic))
            {
                sf.Alignment = StringAlignment.Near;
                sf.LineAlignment = StringAlignment.Near;

                using (var path = new GraphicsPath())
                {
                    path.AddString(label, family, (int)FontStyle.Bold, 100f, PointF.Empty, sf);
                    var rawBounds = path.GetBounds();
                    if (rawBounds.Width > 0f && rawBounds.Height > 0f)
                    {
                        float scale = targetInkH / rawBounds.Height;
                        if (rawBounds.Width * scale > maxInkW)
                        {
                            scale = maxInkW / rawBounds.Width;
                        }

                        float cx = badgeRect.Left + badgeRect.Width * 0.5f;
                        float cy = badgeRect.Top + badgeRect.Height * 0.5f;
                        float rawCx = rawBounds.Left + rawBounds.Width * 0.5f;
                        float rawCy = rawBounds.Top + rawBounds.Height * 0.5f;

                        using (var m = new Matrix())
                        {
                            m.Translate(cx - rawCx * scale, cy - rawCy * scale);
                            m.Scale(scale, scale);
                            path.Transform(m);
                        }
                    }

                    // Soft subtle shadow under white letters for crisp legibility on glossy glass
                    using (var shadowPath = (GraphicsPath)path.Clone())
                    using (var sm = new Matrix())
                    {
                        sm.Translate(0f, Math.Max(1.5f, badgeRect.Height * 0.03f));
                        shadowPath.Transform(sm);
                        using (var sb = new SolidBrush(Color.FromArgb(64, 8, 36, 92)))
                        {
                            g.FillPath(sb, shadowPath);
                        }
                    }

                    using (var wb = new SolidBrush(Color.FromArgb(252, 255, 255, 255)))
                    {
                        g.FillPath(wb, path);
                    }
                }
            }
        }
        return bmp;
    }

    public static void SaveMultiResIco(Bitmap master512, string icoPath)
    {
        int[] sizes = { 16, 24, 32, 48, 64, 128, 256 };
        var pngFrames = new List<byte[]>();
        foreach (int s in sizes)
        {
            using (var frame = new Bitmap(s, s, PixelFormat.Format32bppArgb))
            using (var g = Graphics.FromImage(frame))
            {
                g.Clear(Color.Transparent);
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.SmoothingMode = SmoothingMode.HighQuality;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                g.DrawImage(master512, 0, 0, s, s);
                using (var ms = new MemoryStream())
                {
                    frame.Save(ms, ImageFormat.Png);
                    pngFrames.Add(ms.ToArray());
                }
            }
        }

        using (var fs = new FileStream(icoPath, FileMode.Create, FileAccess.Write))
        using (var bw = new BinaryWriter(fs))
        {
            bw.Write((ushort)0);
            bw.Write((ushort)1);
            bw.Write((ushort)sizes.Length);
            int offset = 6 + 16 * sizes.Length;
            for (int i = 0; i < sizes.Length; i++)
            {
                byte dim = (byte)(sizes[i] >= 256 ? 0 : sizes[i]);
                bw.Write(dim);
                bw.Write(dim);
                bw.Write((byte)0);
                bw.Write((byte)0);
                bw.Write((ushort)1);
                bw.Write((ushort)32);
                bw.Write((uint)pngFrames[i].Length);
                bw.Write((uint)offset);
                offset += pngFrames[i].Length;
            }
            foreach (var bytes in pngFrames)
            {
                bw.Write(bytes);
            }
        }
    }

    public static void SavePreviewSheet(Bitmap appIcon, Dictionary<string, Bitmap> docIcons, string previewPath)
    {
        string[] keys = { "ZIP", "7Z", "RAR", "TAR", "GZ", "ISO" };
        int W = 1040, H = 560;
        using (var canvas = new Bitmap(W, H, PixelFormat.Format32bppArgb))
        using (var g = Graphics.FromImage(canvas))
        {
            g.SmoothingMode = SmoothingMode.HighQuality;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;

            // Top half: Windows Light Explorer background; Bottom half: Dark mode background
            using (var lightBg = new SolidBrush(Color.FromArgb(245, 247, 250)))
                g.FillRectangle(lightBg, 0, 0, W, H / 2);
            using (var darkBg = new SolidBrush(Color.FromArgb(26, 29, 38)))
                g.FillRectangle(darkBg, 0, H / 2, W, H / 2);

            using (var font = new Font("Segoe UI", 13, FontStyle.Bold))
            {
                for (int band = 0; band < 2; band++)
                {
                    int yBase = band * (H / 2) + 22;
                    Color textColor = band == 0 ? Color.FromArgb(30, 35, 45) : Color.FromArgb(232, 238, 248);
                    using (var tb = new SolidBrush(textColor))
                    {
                        g.DrawString(band == 0 ? "Light Mode (128 / 48 / 32 / 16 px)" : "Dark Mode (128 / 48 / 32 / 16 px)",
                            font, tb, 24, yBase);

                        // Draw App icon + 6 archive icons
                        int x = 24;
                        Action<string, Bitmap> drawColumn = (name, img) =>
                        {
                            g.DrawImage(img, x, yBase + 30, 112, 112);
                            g.DrawImage(img, x, yBase + 154, 48, 48);
                            g.DrawImage(img, x + 56, yBase + 170, 32, 32);
                            g.DrawImage(img, x + 94, yBase + 186, 16, 16);
                            g.DrawString(name, font, tb, x + 32, yBase + 212);
                            x += 142;
                        };

                        drawColumn("App", appIcon);
                        foreach (var k in keys)
                        {
                            if (docIcons.ContainsKey(k)) drawColumn(k, docIcons[k]);
                        }
                    }
                }
            }
            canvas.Save(previewPath, ImageFormat.Png);
        }
    }
}
"@

foreach ($p in @($AppIconSource, $BlankDocSource, $ZipDocSource)) {
    if (-not (Test-Path $p)) {
        throw "找不到图标源文件: $p"
    }
}

Write-Host "1. 生成 PrismZip 主程序图标 (PrismZip.png + PrismZip.ico)..."
$AppMaster = [PrismIconBuilder]::BuildAppIconMaster($AppIconSource, 512)
$AppMaster.Save((Join-Path $AssetsDir "PrismZip.png"), [System.Drawing.Imaging.ImageFormat]::Png)
[PrismIconBuilder]::SaveMultiResIco($AppMaster, (Join-Path $AssetsDir "PrismZip.ico"))

Write-Host "2. 生成 ZIP 专属文件图标 (Assets\FileIcons\zip.ico)..."
$ZipMaster = [PrismIconBuilder]::PrepareTransparentDocMaster($ZipDocSource, 512)
[PrismIconBuilder]::SaveMultiResIco($ZipMaster, (Join-Path $FileIconsDir "zip.ico"))

Write-Host "3. 基于空白母版批量合成全套压缩格式图标 (Assets\FileIcons\*.ico)..."
$BlankMaster = [PrismIconBuilder]::PrepareTransparentDocMaster($BlankDocSource, 512)
[PrismIconBuilder]::SaveMultiResIco($BlankMaster, (Join-Path $FileIconsDir "archive.ico"))
$BadgeRect = [PrismIconBuilder]::DetectBadgeRect($BlankMaster)
Write-Host ("   检测到胶囊区域: X={0:N0}, Y={1:N0}, W={2:N0}, H={3:N0}" -f $BadgeRect.X, $BadgeRect.Y, $BadgeRect.Width, $BadgeRect.Height)

# Format definitions: fileName -> (DisplayLabel, OptionalHueShiftDeg when -ColorCodedBadges is set)
$Formats = [ordered]@{
    "7z"   = @("7Z",   58.0)   # Violet-Purple
    "rar"  = @("RAR", 142.0)   # Coral-Rose
    "tar"  = @("TAR", -38.0)   # Teal-Cyan
    "gz"   = @("GZ",  -48.0)   # Emerald-Teal
    "xz"   = @("XZ",  -28.0)   # Ice-Cyan
    "zst"  = @("ZST",  36.0)   # Indigo
    "bz2"  = @("BZ2", -58.0)   # Mint
    "iso"  = @("ISO", 172.0)   # Amber-Orange
    "cab"  = @("CAB", -16.0)   # Sky-Blue
    "wim"  = @("WIM",  22.0)   # Royal-Blue
    "dmg"  = @("DMG", 155.0)   # Warm-Coral
    "lz4"  = @("LZ4",  46.0)   # Purple-Blue
    "001"  = @("001",   0.0)   # Classic Blue
}

$PreviewMap = New-Object 'System.Collections.Generic.Dictionary[string,System.Drawing.Bitmap]'
$PreviewMap.Add("ZIP", $ZipMaster)

foreach ($kv in $Formats.GetEnumerator()) {
    $name = $kv.Key
    $label = $kv.Value[0]
    $shift = if ($ColorCodedBadges) { [float]$kv.Value[1] } else { 0.0 }
    $bmp = [PrismIconBuilder]::StampFormatLabel($BlankMaster, $BadgeRect, $label, $shift)
    [PrismIconBuilder]::SaveMultiResIco($bmp, (Join-Path $FileIconsDir "$name.ico"))
    if ($label -in @("7Z", "RAR", "TAR", "GZ", "ISO")) {
        $PreviewMap.Add($label, $bmp)
    } else {
        $bmp.Dispose()
    }
}

$PreviewPath = Join-Path $AssetsDir "IconPreview.png"
[PrismIconBuilder]::SavePreviewSheet($AppMaster, $PreviewMap, $PreviewPath)

foreach ($v in $PreviewMap.Values) { $v.Dispose() }
$BlankMaster.Dispose()
$AppMaster.Dispose()

Write-Host "全部图标生成完成！预览对比图已保存至: $PreviewPath"
