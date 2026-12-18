// render.js: the page renderer behind Books and arXiv. It runs under
// `mutool run` and keeps one document open, so turning a page doesn't
// reload the file. One command per line on stdin, fields split by tabs:
//   open <path> <w> <h> <em> [css file]  ok <pages> <reflowable> <title> <author>
//   layout <w> <h> <em>        ok <pages>        (reflowable documents only)
//   bounds <page>              ok <w> <h>        (in points)
//   render <page> <scale> <out.pgm>  ok <w> <h>  (grey, white background)
//   text <page>                ok <the first words on the page>
//   words <page>               w <line> <x0> <y0> <x1> <y1> <word> per word, then ok
//                              (boxes in points; line counts the page's lines from 0)
//   outline                    o <depth> <page> <title> per entry, then ok
// Anything that fails answers err and a message.
// The css file holds the reader's style (font, spacing, margins), added to
// the base below. It is a file because readline keeps only 255 characters
// of a line. MuPDF keeps chapters it has already styled, so a new style
// takes a new open, not a layout.
var BASE_CSS = "body { margin: 0.4em 0 !important; } p { text-align: justify; hyphens: auto; }";

var doc = null;

function clean(s) { return String(s || "").replace(/[\t\r\n]+/g, " ").replace(/^\s+|\s+$/g, ""); }
function out(a) { print(a.join("\t")); }

// The words of a page, split at white space, each with the box round its
// characters. Books picks the word under a finger from these.
function words(page) {
    var line = -1, word = "", box = null, count = 0;
    function flush() {
        if (word && count++ < 1500) out(["w", line, box[0].toFixed(1), box[1].toFixed(1), box[2].toFixed(1), box[3].toFixed(1), word]);
        word = "";
        box = null;
    }
    page.toStructuredText().walk({
        beginLine: function () { flush(); line++; },
        onChar: function (c, origin, font, size, q) {
            if (/\s/.test(c)) { flush(); return; }
            var x0 = Math.min(q[0], q[4]), y0 = Math.min(q[1], q[3]), x1 = Math.max(q[2], q[6]), y1 = Math.max(q[5], q[7]);
            word += c;
            box = box ? [Math.min(box[0], x0), Math.min(box[1], y0), Math.max(box[2], x1), Math.max(box[3], y1)] : [x0, y0, x1, y1];
        },
        endLine: flush
    });
}

function walk(items, depth, list) {
    for (var i = 0; i < items.length; i++) {
        var it = items[i], page = -1;
        try {
            var loc = doc.resolveLink(it.uri);
            page = typeof loc === "number" ? loc : doc.pageNumberFromLocation(loc);
        } catch (e) {}
        list.push(["o", depth, page, clean(it.title)]);
        if (it.down) walk(it.down, depth + 1, list);
    }
}

for (;;) {
    var line = readline();
    if (line === null || line === undefined) break;
    var f = String(line).split("\t");
    try {
        if (f[0] === "open") {
            setUserCSS(BASE_CSS + (f[5] ? readFile(f[5]).asString() : ""), true);
            doc = Document.openDocument(f[1]);
            var reflow = doc.isReflowable();
            if (reflow) doc.layout(+f[2], +f[3], +f[4]);
            out(["ok", doc.countPages(), reflow ? 1 : 0, clean(doc.getMetaData("info:Title")), clean(doc.getMetaData("info:Author"))]);
        } else if (f[0] === "layout") {
            doc.layout(+f[1], +f[2], +f[3]);
            out(["ok", doc.countPages()]);
        } else if (f[0] === "bounds") {
            var b = doc.loadPage(+f[1]).getBounds();
            out(["ok", b[2] - b[0], b[3] - b[1]]);
        } else if (f[0] === "render") {
            var s = +f[2];
            var pix = doc.loadPage(+f[1]).toPixmap(Matrix.scale(s, s), ColorSpace.DeviceGray, false);
            pix.saveAsPNM(f[3]);
            out(["ok", pix.getWidth(), pix.getHeight()]);
        } else if (f[0] === "text") {
            var t = clean(doc.loadPage(+f[1]).toStructuredText().asText());
            out(["ok", t.substring(0, 160)]);
        } else if (f[0] === "words") {
            words(doc.loadPage(+f[1]));
            out(["ok"]);
        } else if (f[0] === "outline") {
            var list = [], o = doc.loadOutline();
            if (o) walk(o, 0, list);
            for (var i = 0; i < list.length && i < 400; i++) out(list[i]);
            out(["ok"]);
        } else {
            out(["err", "unknown command"]);
        }
    } catch (e) {
        out(["err", clean(e)]);
    }
}
