// Draws the TPlayer app icon and writes resources/macos/AppIcon.icns (then run scripts/make-icon-assets.sh).
//
//   swift scripts/make-icon.swift [resources/macos/AppIcon.icns] [--png preview.png]
//
// A film strip whose middle frame is lit (teal, the app's accent colour) with a "next frame" glyph,
// above the seek bar: frame-by-frame stepping. Drawn as vectors at every size of the iconset;
// small sizes drop the fine details.

import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

func rgb(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 255) / 255, green: CGFloat((hex >> 8) & 255) / 255,
            blue: CGFloat(hex & 255) / 255, alpha: a)
}

/// macOS icon shape: superellipse ("squircle") on the 1024 grid's 824 pt body.
func squircle(_ r: CGRect, n: CGFloat = 5) -> CGPath {
    let p = CGMutablePath()
    let a = r.width / 2, b = r.height / 2, cx = r.midX, cy = r.midY
    let steps = 720
    for i in 0...steps {
        let t = CGFloat(i) / CGFloat(steps) * 2 * .pi
        let c = cos(t), s = sin(t)
        let x = cx + a * (c < 0 ? -1 : 1) * pow(abs(c), 2 / n)
        let y = cy + b * (s < 0 ? -1 : 1) * pow(abs(s), 2 / n)
        if i == 0 { p.move(to: CGPoint(x: x, y: y)) } else { p.addLine(to: CGPoint(x: x, y: y)) }
    }
    p.closeSubpath()
    return p
}

func linear(_ ctx: CGContext, _ rect: CGRect, _ top: CGColor, _ bottom: CGColor) {
    let g = CGGradient(colorsSpace: CGColorSpace(name: CGColorSpace.sRGB), colors: [bottom, top] as CFArray, locations: [0, 1])!
    ctx.drawLinearGradient(g, start: CGPoint(x: rect.midX, y: rect.minY), end: CGPoint(x: rect.midX, y: rect.maxY), options: [])
}

func roundRect(_ r: CGRect, _ radius: CGFloat) -> CGPath {
    CGPath(roundedRect: r, cornerWidth: radius, cornerHeight: radius, transform: nil)
}

func draw(size px: Int) -> CGImage {
    let cs = CGColorSpace(name: CGColorSpace.sRGB)!
    let ctx = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    let k = CGFloat(px) / 1024
    ctx.scaleBy(x: k, y: k)
    ctx.interpolationQuality = .high
    let detail = px >= 64
    let tiny = px <= 32

    // Body with a soft drop shadow.
    let body = CGRect(x: 100, y: 100, width: 824, height: 824)
    let shape = squircle(body)
    ctx.saveGState()
    if detail { ctx.setShadow(offset: CGSize(width: 0, height: -12), blur: 28, color: rgb(0x000000, 0.35)) }
    ctx.addPath(shape)
    ctx.setFillColor(rgb(0x0B121C))
    ctx.fillPath()
    ctx.restoreGState()

    ctx.saveGState()
    ctx.addPath(shape)
    ctx.clip()
    linear(ctx, body, rgb(0x1B2D44), rgb(0x070B12))
    // Faint light from the top.
    let glow = CGGradient(colorsSpace: cs, colors: [rgb(0x5FA8D3, 0.22), rgb(0x5FA8D3, 0)] as CFArray, locations: [0, 1])!
    ctx.drawRadialGradient(glow, startCenter: CGPoint(x: 512, y: 980), startRadius: 0,
                           endCenter: CGPoint(x: 512, y: 980), endRadius: 620, options: [])

    // Film strip.
    let band = tiny ? CGRect(x: 60, y: 330, width: 904, height: 400) : CGRect(x: 60, y: 430, width: 904, height: 320)
    ctx.saveGState()
    if detail { ctx.setShadow(offset: CGSize(width: 0, height: -10), blur: 24, color: rgb(0x000000, 0.45)) }
    ctx.addRect(band)
    ctx.setFillColor(rgb(0x1A2331))
    ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addRect(band)
    ctx.clip()
    linear(ctx, band, rgb(0x263244), rgb(0x161E2A))
    ctx.restoreGState()
    if detail {
        // Sprocket holes.
        ctx.setFillColor(rgb(0x070B11))
        var x: CGFloat = 112
        while x < 920 {
            ctx.addPath(roundRect(CGRect(x: x, y: 446, width: 36, height: 28), 7))
            ctx.addPath(roundRect(CGRect(x: x, y: 706, width: 36, height: 28), 7))
            x += 72
        }
        ctx.fillPath()
    }

    // Frames: neighbours dim, the current one lit.
    let fy: CGFloat = tiny ? 400 : 490, fh: CGFloat = tiny ? 260 : 200
    let fw: CGFloat = tiny ? 250 : 200, gap: CGFloat = tiny ? 40 : 32
    let center = CGRect(x: 512 - fw / 2, y: fy, width: fw, height: fh)
    for dx in [-(fw + gap), fw + gap] {
        let r = center.offsetBy(dx: dx, dy: 0)
        ctx.saveGState()
        ctx.addPath(roundRect(r, 14))
        ctx.clip()
        linear(ctx, r, rgb(0x3A4B63), rgb(0x243246))
        ctx.restoreGState()
    }
    ctx.saveGState()
    ctx.setShadow(offset: .zero, blur: detail ? 46 : 0, color: rgb(0x2FD9C9, 0.75))
    ctx.addPath(roundRect(center, 16))
    ctx.setFillColor(rgb(0x22C3BC))
    ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(roundRect(center, 16))
    ctx.clip()
    linear(ctx, center, rgb(0x5BEEDD), rgb(0x0F8FA6))
    ctx.restoreGState()
    if detail {
        ctx.addPath(roundRect(center.insetBy(dx: 3, dy: 3), 13))
        ctx.setStrokeColor(rgb(0xFFFFFF, 0.55))
        ctx.setLineWidth(5)
        ctx.strokePath()
    }

    // "Next frame" glyph: ▶|
    let cy = center.midY, gh: CGFloat = tiny ? 150 : 116
    let tri = CGMutablePath()
    let left = 512 - gh * 0.52
    tri.move(to: CGPoint(x: left, y: cy - gh / 2))
    tri.addLine(to: CGPoint(x: left, y: cy + gh / 2))
    tri.addLine(to: CGPoint(x: left + gh * 0.76, y: cy))
    tri.closeSubpath()
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -3), blur: detail ? 8 : 0, color: rgb(0x00343A, 0.45))
    ctx.addPath(tri)
    ctx.addPath(roundRect(CGRect(x: left + gh * 0.84, y: cy - gh / 2, width: gh * 0.2, height: gh), gh * 0.05))
    ctx.setFillColor(rgb(0xFFFFFF))
    ctx.fillPath()
    ctx.restoreGState()

    // Seek bar: played part, keyframe ticks, knob under the current frame.
    if !tiny {
        let ty: CGFloat = 290
        ctx.addPath(roundRect(CGRect(x: 214, y: ty - 7, width: 596, height: 14), 7))
        ctx.setFillColor(rgb(0x2A3647))
        ctx.fillPath()
        ctx.addPath(roundRect(CGRect(x: 214, y: ty - 7, width: 298, height: 14), 7))
        ctx.setFillColor(rgb(0x2BC9C0))
        ctx.fillPath()
        if detail {
            ctx.setFillColor(rgb(0x50627C))
            for x in stride(from: 254 as CGFloat, through: 780, by: 104) {
                ctx.addPath(roundRect(CGRect(x: x - 3, y: ty - 44, width: 6, height: 20), 3))
            }
            ctx.fillPath()
        }
        ctx.saveGState()
        if detail { ctx.setShadow(offset: CGSize(width: 0, height: -3), blur: 8, color: rgb(0x000000, 0.5)) }
        ctx.addEllipse(in: CGRect(x: 512 - 26, y: ty - 26, width: 52, height: 52))
        ctx.setFillColor(rgb(0xFFFFFF))
        ctx.fillPath()
        ctx.restoreGState()
    }
    ctx.restoreGState()

    // Hairline edge.
    if detail {
        ctx.addPath(squircle(body.insetBy(dx: 1.5, dy: 1.5)))
        ctx.setStrokeColor(rgb(0xFFFFFF, 0.10))
        ctx.setLineWidth(3)
        ctx.strokePath()
    }
    return ctx.makeImage()!
}

func writePNG(_ img: CGImage, _ url: URL) {
    let d = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(d, img, nil)
    CGImageDestinationFinalize(d)
}

var args = Array(CommandLine.arguments.dropFirst())
var preview: String?
if let i = args.firstIndex(of: "--png"), i + 1 < args.count { preview = args[i + 1]; args.removeSubrange(i...i + 1) }
let out = URL(fileURLWithPath: args.first ?? "resources/macos/AppIcon.icns")

let set = FileManager.default.temporaryDirectory.appendingPathComponent("TPlayer-\(UUID().uuidString).iconset")
try FileManager.default.createDirectory(at: set, withIntermediateDirectories: true)
defer { try? FileManager.default.removeItem(at: set) }
for base in [16, 32, 128, 256, 512] {
    writePNG(draw(size: base), set.appendingPathComponent("icon_\(base)x\(base).png"))
    writePNG(draw(size: base * 2), set.appendingPathComponent("icon_\(base)x\(base)@2x.png"))
}
if let preview { writePNG(draw(size: 1024), URL(fileURLWithPath: preview)) }
try FileManager.default.createDirectory(at: out.deletingLastPathComponent(), withIntermediateDirectories: true)
let p = Process()
p.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
p.arguments = ["-c", "icns", set.path, "-o", out.path]
try p.run()
p.waitUntilExit()
guard p.terminationStatus == 0 else { print("iconutil failed"); exit(1) }
print("wrote \(out.path)")
