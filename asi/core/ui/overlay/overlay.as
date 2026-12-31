// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
var STAGE_W = 1280;
var MARK_FRAME = 1254;
var ORANGE = 0xFF9A52;
var ERROR = 0xFF9585;
var ERROR_EDGE = 0xFF6B57;
var ERROR_TEXT = 0xFFF3EF;
var GREEN = 0x5FE0A0;
var NAVY = 0x0E1526;
var GOLD = 0xE3B25A;

var freeLeft = 40;
var freeTop = 180;
var freeRight = 640;
var freeBottom = 600;
var cardTitle = "";
var cardSub = "";
var cardPending = false;
var cardWarn = false;
var rows = [];
var hintText = "";
var footText = "";
var footLink = "";
var pulse = [];
var ticks = 0;
var rowY = [];
var values = [];
var valueX = 0;
var editState = "";
var editText = "";
var editPaste = false;
var editKeys = new Object();
var fading = [];

function area(left, top, right, bottom)
{
   freeLeft = left;
   freeTop = top;
   freeRight = right;
   freeBottom = bottom;
}

function card(title, sub, pending, warn)
{
   cardTitle = title;
   cardSub = sub == undefined ? "" : sub;
   cardPending = pending == true;
   cardWarn = warn == true;
   rows = [];
}

function row(label, value, style)
{
   rows.push({label:label, value:value, style:style});
}

function hint(s)
{
   hintText = s;
}

function footer(text, link)
{
   footText = text;
   footLink = link;
}

var overlayBuilds = {card:0, brand:0, bar:0, chip:0, choosing:0, edit:0};
var CARD_ROWS = 8;
var cardDropped = 0;
var editOn = false;

function hide()
{
   endEdit();
   if(_root.ui != undefined)
   {
      _root.ui._visible = false;
   }
   pulse = [];
}

function label(parent, kind, depth, x, y, s, size, color, width, spacing)
{
   var mc = parent.attachMovie(kind, "t" + depth, depth, {_x:x, _y:y});
   labelSet(mc, s, size, color, width, spacing);
   return mc;
}

function labelSet(mc, s, size, color, width, spacing)
{
   mc.tf.text = s;
   var f = new TextFormat();
   f.size = size;
   f.color = color;
   if(spacing != undefined)
   {
      f.letterSpacing = spacing;
   }
   mc.tf.setTextFormat(f);
   if(width != undefined)
   {
      mc.tf._width = width;
   }
   mc._visible = true;
   return mc;
}

function fitLabel(mc, s, size, color, width)
{
   var w = mc.tf.textWidth + 4;
   if(w <= width)
   {
      return undefined;
   }
   var smaller = Math.max(10, Math.floor(size * width / w));
   labelSet(mc, s, smaller, color, width);
   mc._y += (size - smaller) * 0.95;
}

function boxDraw(mc, x, y, w, h)
{
   mc.clear();
   mc.lineStyle(1, EDGE, 100);
   mc.beginFill(FILL, FILL_ALPHA);
   mc.moveTo(x, y);
   mc.lineTo(x + w, y);
   mc.lineTo(x + w, y + h - 12);
   mc.lineTo(x + w - 12, y + h);
   mc.lineTo(x, y + h);
   mc.lineTo(x, y);
   mc.endFill();
   mc._visible = true;
   return mc;
}

function rect(mc, x, y, w, h)
{
   mc.moveTo(x, y);
   mc.lineTo(x + w, y);
   mc.lineTo(x + w, y + h);
   mc.lineTo(x, y + h);
   mc.lineTo(x, y);
}

function roundRect(mc, x, y, w, h, r)
{
   mc.moveTo(x + r, y);
   mc.lineTo(x + w - r, y);
   mc.curveTo(x + w, y, x + w, y + r);
   mc.lineTo(x + w, y + h - r);
   mc.curveTo(x + w, y + h, x + w - r, y + h);
   mc.lineTo(x + r, y + h);
   mc.curveTo(x, y + h, x, y + h - r);
   mc.lineTo(x, y + r);
   mc.curveTo(x, y, x + r, y);
}

function hairline(mc, x, y, w, color, alpha)
{
   mc.lineStyle(1, color, alpha);
   mc.moveTo(x, y);
   mc.lineTo(x + w, y);
   mc.lineStyle();
}

function dot(parent, depth, cx, cy, r, color)
{
   var mc = parent.createEmptyMovieClip("d" + depth, depth);
   var k = r * 0.4142;
   var d = r * 0.7071;
   mc.beginFill(color, 100);
   mc.moveTo(cx + r, cy);
   mc.curveTo(cx + r, cy + k, cx + d, cy + d);
   mc.curveTo(cx + k, cy + r, cx, cy + r);
   mc.curveTo(cx - k, cy + r, cx - d, cy + d);
   mc.curveTo(cx - r, cy + k, cx - r, cy);
   mc.curveTo(cx - r, cy - k, cx - d, cy - d);
   mc.curveTo(cx - k, cy - r, cx, cy - r);
   mc.curveTo(cx + k, cy - r, cx + d, cy - d);
   mc.curveTo(cx + r, cy - k, cx + r, cy);
   mc.endFill();
   return mc;
}

function tile(parent, depth, x, y, size, ring)
{
   var mc = parent.createEmptyMovieClip("m" + depth, depth);
   if(ring)
   {
      mc.lineStyle(1, GOLD, 35);
   }
   mc.beginFill(NAVY, 100);
   roundRect(mc, x, y, size, size, Math.max(2, size / 10));
   mc.endFill();
   var mark = mc.attachMovie("MellowFellowsMark", "mark", 1);
   mark._xscale = size * 100 / MARK_FRAME;
   mark._yscale = mark._xscale;
   mark._x = x;
   mark._y = y;
   return mc;
}

function lockIcon(parent, depth, x, y, color)
{
   var mc = parent.createEmptyMovieClip("l" + depth, depth);
   mc.lineStyle(1.5, color, 100);
   rect(mc, x + 1.5, y + 7, 11, 8);
   mc.moveTo(x + 4, y + 7);
   mc.lineTo(x + 4, y + 4.5);
   mc.curveTo(x + 4, y + 1.5, x + 7, y + 1.5);
   mc.curveTo(x + 10, y + 1.5, x + 10, y + 4.5);
   mc.lineTo(x + 10, y + 7);
   return mc;
}

function warnIcon(parent, depth, x, y, color)
{
   var mc = parent.createEmptyMovieClip("w" + depth, depth);
   mc.lineStyle(1.5, color, 100);
   mc.moveTo(x + 7, y + 1);
   mc.lineTo(x + 13, y + 12);
   mc.lineTo(x + 1, y + 12);
   mc.lineTo(x + 7, y + 1);
   mc.moveTo(x + 7, y + 5);
   mc.lineTo(x + 7, y + 8.5);
   mc.moveTo(x + 7, y + 10);
   mc.lineTo(x + 7, y + 10.6);
   return mc;
}

function cardBuild()
{
   var ui = _root.createEmptyMovieClip("ui", 1);
   overlayBuilds.card++;
   ui.createEmptyMovieClip("b1", 1);
   ui.createEmptyMovieClip("b2", 2);
   ui.tDot = dot(ui, 3, 0, 0, 4, ORANGE);
   ui.tWarn = warnIcon(ui, 4, 0, 0, ORANGE);
   ui.tTitle = label(ui, "BioMassText", 5, 0, 0, "", 17, TITLE);
   ui.tSub = label(ui, "BioMassText", 6, 0, 0, "", 17, SUB);
   ui.slots = [];
   var i = 0;
   while(i < CARD_ROWS)
   {
      var base = 10 + i * 10;
      var s = new Object();
      s.lab = label(ui, "MyriadText", base, 0, 0, "", 16, LABEL);
      s.dot = dot(ui, base + 1, 0, 0, 4, ORANGE);
      s.frame = ui.createEmptyMovieClip("f" + (base + 2), base + 2);
      s.warnO = warnIcon(ui, base + 3, 0, 0, ORANGE);
      s.warnE = warnIcon(ui, base + 4, 0, 0, ERROR);
      s.valM = label(ui, "MyriadText", base + 5, 0, 0, "", 16, VALUE);
      s.valB = label(ui, "BioMassText", base + 6, 0, 0, "", 15, ADDRESS);
      ui.slots.push(s);
      i++;
   }
   ui.hintT = label(ui, "MyriadBlock", 200, 0, 0, "", 16, HINT);
   ui.footHair = ui.createEmptyMovieClip("h201", 201);
   ui.footTile = tile(ui, 202, 0, 0, 30, false);
   ui.footT = label(ui, "MyriadText", 203, 0, 0, "", 13, FOOT);
   ui.footLink = label(ui, "MyriadText", 204, 0, 0, "", 13, FOOT);
}

function cardHideAll(ui)
{
   var parts = [ui.b1, ui.b2, ui.tDot, ui.tWarn, ui.tTitle, ui.tSub, ui.hintT, ui.footHair, ui.footTile, ui.footT, ui.footLink];
   var i = 0;
   while(i < ui.slots.length)
   {
      var s = ui.slots[i];
      parts.push(s.lab, s.dot, s.frame, s.warnO, s.warnE, s.valM, s.valB);
      i++;
   }
   i = 0;
   while(i < parts.length)
   {
      parts[i]._visible = false;
      i++;
   }
}

function show()
{
   hide();
   if(_root.ui == undefined)
   {
      cardBuild();
   }
   var ui = _root.ui;
   cardHideAll(ui);
   ui._visible = true;
   var width = freeRight - freeLeft;
   var pad = 28;
   rowY = [];
   values = [];
   valueX = freeLeft + pad + 200;
   cardDropped = 0;
   var cardBottom = freeTop - 40;
   if(cardTitle != "")
   {
      var y = freeTop + 22;
      var tx = freeLeft + pad;
      if(cardPending)
      {
         ui.tDot._x = tx + 4;
         ui.tDot._y = y + 11;
         ui.tDot._visible = true;
         pulse.push(ui.tDot);
         tx += 18;
      }
      else if(cardWarn)
      {
         ui.tWarn._x = tx;
         ui.tWarn._y = y + 4;
         ui.tWarn._visible = true;
         tx += 22;
      }
      var t = labelSet(ui.tTitle, cardTitle, 17, TITLE);
      t._x = tx;
      t._y = y;
      if(cardSub != "")
      {
         labelSet(ui.tSub, cardSub, 17, SUB);
         ui.tSub._x = tx + t.tf.textWidth + 10;
         ui.tSub._y = y;
      }
      y += 38;
      var i = 0;
      while(i < rows.length)
      {
         if(i >= CARD_ROWS)
         {
            cardDropped = rows.length - CARD_ROWS;
            break;
         }
         var r = rows[i];
         var s = ui.slots[i];
         labelSet(s.lab, r.label, 16, LABEL);
         s.lab._x = freeLeft + pad;
         s.lab._y = y;
         fitLabel(s.lab, r.label, 16, LABEL, valueX - 10 - s.lab._x);
         rowY.push(y);
         var vx = valueX;
         var size = 16;
         var color = VALUE;
         var v = s.valM;
         if(r.style == 1)
         {
            s.dot._x = vx + 4;
            s.dot._y = y + 11;
            s.dot._visible = true;
            pulse.push(s.dot);
            vx += 16;
            color = ORANGE;
         }
         else if(r.style == 2)
         {
            v = s.valB;
            size = 15;
            color = ADDRESS;
         }
         else if(r.style == 3)
         {
            color = DIM;
         }
         else if(r.style == 4)
         {
            s.frame.clear();
            s.frame.lineStyle(1, ERROR_EDGE, 100);
            s.frame.beginFill(0x280C0A, 55);
            rect(s.frame, vx - 8, y - 3, freeRight - pad - vx + 8, 28);
            s.frame.endFill();
            s.frame._visible = true;
            color = ERROR_TEXT;
         }
         else if(r.style == 5)
         {
            s.warnE._x = vx;
            s.warnE._y = y + 3;
            s.warnE._visible = true;
            vx += 20;
            size = 14;
            color = ERROR;
         }
         else if(r.style == 6)
         {
            s.warnO._x = vx;
            s.warnO._y = y + 3;
            s.warnO._visible = true;
            vx += 20;
            color = ORANGE;
         }
         else if(r.style == 7)
         {
            color = ORANGE;
         }
         labelSet(v, r.value, size, color, freeRight - pad - vx);
         v._x = vx;
         v._y = y + (r.style == 2 ? 2 : 0);
         fitLabel(v, r.value, size, color, freeRight - pad - vx);
         values.push(v);
         y += r.style == 4 ? 32 : 28;
         i++;
      }
      cardBottom = y + 16;
      boxDraw(ui.b1, freeLeft, freeTop, width, cardBottom - freeTop);
   }
   if(hintText == "" && footText == "")
   {
      return undefined;
   }
   var textHeight = 0;
   var h = undefined;
   if(hintText != "")
   {
      h = labelSet(ui.hintT, hintText, 16, HINT, width - 2 * pad);
      h._x = freeLeft + pad;
      textHeight = h.tf.textHeight + 4;
   }
   var footHeight = footText == "" ? 0 : (textHeight > 0 ? 14 : 0) + 10 + 30;
   var hintHeight = 16 + textHeight + footHeight + 12;
   var hintTop = Math.max(cardBottom + 40, freeBottom - hintHeight);
   if(h != undefined)
   {
      h._y = hintTop + 16;
   }
   if(footText != "")
   {
      var fy = hintTop + 16 + textHeight + (textHeight > 0 ? 14 : 0);
      ui.footHair.clear();
      hairline(ui.footHair, freeLeft + pad, fy, width - 2 * pad, HAIR, 30);
      ui.footHair._visible = true;
      ui.footTile._x = freeLeft + pad;
      ui.footTile._y = fy + 10;
      ui.footTile._visible = true;
      labelSet(ui.footT, footText, 13, FOOT);
      ui.footT._x = freeLeft + pad + 40;
      ui.footT._y = fy + 15;
      var link = labelSet(ui.footLink, footLink, 13, FOOT);
      link._x = freeRight - pad - link.tf.textWidth - 4;
      link._y = fy + 15;
   }
   boxDraw(ui.b2, freeLeft, hintTop, width, hintHeight);
}

function brandBuild()
{
   var mc = _root.createEmptyMovieClip("brandMC", 2);
   overlayBuilds.brand++;
   var shade = mc.createEmptyMovieClip("shade", 1);
   shade.beginGradientFill("linear", [SHADE, SHADE], [60, 0], [0, 255], {matrixType:"box", x:0, y:0, w:100, h:100, r:0});
   rect(shade, 0, 0, 100, 100);
   shade.endFill();
   mc.createEmptyMovieClip("line", 2);
   mc.createEmptyMovieClip("tag", 4);
   tile(mc, 5, 0, 0, 64, true);
   label(mc, "BioMassText", 10, 0, 0, "", 15, TITLE, undefined, 2);
   label(mc, "BioMassText", 11, 0, 0, "", 10, SUB);
   label(mc, "MyriadText", 12, 0, 0, "", 15, VALUE);
   label(mc, "MyriadText", 13, 0, 0, "", 15, VALUE);
   label(mc, "MyriadBlock", 14, 0, 0, "", 12, DIM);
}

function brand(left, top, width, title, version, line1, line2, note)
{
   if(_root.brandMC == undefined)
   {
      brandBuild();
   }
   var mc = _root.brandMC;
   var pad = 16;
   var logoSize = 64;
   var x = left + pad + logoSize + 14;
   var y = top + pad;
   var t = labelSet(mc.t10, title, 15, TITLE, undefined, 2);
   t._x = x;
   t._y = y;
   var tagX = x + t.tf.textWidth + 16;
   var v = labelSet(mc.t11, version, 10, SUB);
   v._x = tagX + 6;
   v._y = y + 4;
   var tag = mc.tag;
   tag.clear();
   tag.lineStyle(1, TAG_EDGE, 100);
   rect(tag, tagX, y + 3, v.tf.textWidth + 16, 17);
   labelSet(mc.t12, line1, 15, VALUE);
   mc.t12._x = x;
   mc.t12._y = y + 25;
   labelSet(mc.t13, line2, 15, VALUE);
   mc.t13._x = x;
   mc.t13._y = y + 44;
   mc.m5._x = left + pad;
   mc.m5._y = y;
   var n = labelSet(mc.t14, note, 12, DIM, width - 2 * pad);
   n._x = left + pad;
   n._y = y + logoSize + 12;
   var height = pad + logoSize + 12 + n.tf.textHeight + 4 + 14;
   mc.shade._x = left;
   mc.shade._y = top;
   mc.shade._xscale = width;
   mc.shade._yscale = height;
   mc.line.clear();
   hairline(mc.line, left, top, width, TOP_LINE, 50);
   mc._visible = true;
   fadeIn(mc);
}

function unbrand()
{
   if(_root.brandMC != undefined)
   {
      _root.brandMC._visible = false;
   }
}

function barBuild()
{
   var mc = _root.createEmptyMovieClip("barMC", 5);
   overlayBuilds.bar++;
   var height = 40;
   var bg = mc.createEmptyMovieClip("bg", 1);
   var m = {matrixType:"box", x:0, y:0, w:STAGE_W, h:height, r:Math.PI / 2};
   bg.beginGradientFill("linear", [BAR_TOP, BAR_BOTTOM], [92, 85], [0, 255], m);
   rect(bg, 0, 0, STAGE_W, height);
   bg.endFill();
   hairline(bg, 0, height, STAGE_W, BAR_LINE, 45);
   lockIcon(mc, 2, 24, 12, ORANGE);
   tile(mc, 3, 0, 0, 26, false);
   var i = 0;
   while(i < 2)
   {
      var sep = mc.createEmptyMovieClip("sep" + i, 6 + i);
      sep.lineStyle(1, BAR_LINE, 30);
      sep.moveTo(0, 9);
      sep.lineTo(0, 31);
      i++;
   }
   label(mc, "BioMassText", 10, 0, 12, "", 12, ORANGE, undefined, 1.5);
   label(mc, "MyriadText", 11, 0, 9, "", 15, VALUE);
   label(mc, "BioMassText", 12, 0, 14, "", 10, FOOT, undefined, 1);
}

function lockbar(lockText, text, tagText)
{
   if(_root.barMC == undefined)
   {
      barBuild();
   }
   var mc = _root.barMC;
   var x = 24 + 22;
   var l = labelSet(mc.t10, lockText, 12, ORANGE, undefined, 1.5);
   l._x = x;
   x += l.tf.textWidth + 16;
   mc.sep0._x = x;
   x += 16;
   labelSet(mc.t11, text, 15, VALUE);
   mc.t11._x = x;
   var tg = labelSet(mc.t12, tagText, 10, FOOT, undefined, 1);
   tg._x = STAGE_W - 24 - tg.tf.textWidth - 4;
   var markX = tg._x - 8 - 26;
   mc.m3._x = markX;
   mc.m3._y = 7;
   mc.sep1._x = markX - 16;
   mc._visible = true;
   fadeIn(mc);
}

function unlockbar()
{
   if(_root.barMC != undefined)
   {
      _root.barMC._visible = false;
   }
}

function chipBuild()
{
   var mc = _root.createEmptyMovieClip("chipMC", 6);
   overlayBuilds.chip++;
   tile(mc, 1, STAGE_W - 24 - 24, 16, 24, false);
   label(mc, "MyriadText", 10, 0, 18, "", 13, CHIP);
   dot(mc, 2, 0, 0, 3.5, GREEN);
   mc._alpha = 85;
}

function chip(text)
{
   if(_root.chipMC == undefined)
   {
      chipBuild();
   }
   var mc = _root.chipMC;
   var right = STAGE_W - 24;
   var t = labelSet(mc.t10, text, 13, CHIP);
   t._x = right - 24 - 10 - t.tf.textWidth - 4;
   mc.d2._x = t._x - 6;
   mc.d2._y = 28;
   mc._visible = true;
}

function unchip()
{
   if(_root.chipMC != undefined)
   {
      _root.chipMC._visible = false;
   }
}

function shadowed(parent, kind, depth, x, y, s, size, color, width, spacing)
{
   var mc = parent.createEmptyMovieClip("s" + depth, depth);
   label(mc, kind, 1, 1, 1, s, size, 0x000000, width, spacing)._alpha = 80;
   mc.tf = label(mc, kind, 2, 0, 0, s, size, color, width, spacing).tf;
   mc._x = x;
   mc._y = y;
   return mc;
}

function eyeIcon(parent, depth, x, y, k, color)
{
   var mc = parent.createEmptyMovieClip("e" + depth, depth);
   mc.lineStyle(1.5, color, 100);
   mc.moveTo(x + 1 * k, y + 7 * k);
   mc.curveTo(x + 4.5 * k, y + 1 * k, x + 10 * k, y + 1 * k);
   mc.curveTo(x + 15.5 * k, y + 1 * k, x + 19 * k, y + 7 * k);
   mc.curveTo(x + 15.5 * k, y + 13 * k, x + 10 * k, y + 13 * k);
   mc.curveTo(x + 4.5 * k, y + 13 * k, x + 1 * k, y + 7 * k);
   mc.lineStyle();
   dot(mc, 1, x + 10 * k, y + 7 * k, 2.6 * k, color);
   return mc;
}

var NAME_GOLD = 0xFFD778;
var NAME_GREEN = 0x6EE66E;
var NAME_BLUE = 0x78C3FF;

var noticeArgs = undefined;
var noticeFade = undefined;
var noticeWidth = 0;
var noticeCentre = false;
var noticeView = {left:0, top:0, right:1280, bottom:720};
var noticeClockStart = undefined;
var noticeCountEnd = undefined;
var noticeClockShown = -1;

function noticeArc(mc, cx, cy, r, a0, a1)
{
   var steps = Math.ceil(Math.abs(a1 - a0) / 45);
   var step = (a1 - a0) / steps * Math.PI / 180;
   var a = a0 * Math.PI / 180;
   var rc = r / Math.cos(step / 2);
   mc.moveTo(cx + r * Math.cos(a), cy + r * Math.sin(a));
   var i = 0;
   while(i < steps)
   {
      var mid = a + step / 2;
      a += step;
      mc.curveTo(cx + rc * Math.cos(mid), cy + rc * Math.sin(mid), cx + r * Math.cos(a), cy + r * Math.sin(a));
      i++;
   }
}

function noticeIcon(parent, depth, name, x, y, color)
{
   if(name == "eye")
   {
      return eyeIcon(parent, depth, x, y + 3, 1, color);
   }
   var mc = parent.createEmptyMovieClip("i" + depth, depth);
   mc.lineStyle(1.6, color, 100);
   if(name == "pause")
   {
      rect(mc, x + 5, y + 3, 3, 14);
      rect(mc, x + 12, y + 3, 3, 14);
   }
   else if(name == "away")
   {
      var r = 8.5;
      var cx = x + 10;
      var cy = y + 10;
      var k = r * 0.4142;
      var d = r * 0.7071;
      mc.moveTo(cx + r, cy);
      mc.curveTo(cx + r, cy + k, cx + d, cy + d);
      mc.curveTo(cx + k, cy + r, cx, cy + r);
      mc.curveTo(cx - k, cy + r, cx - d, cy + d);
      mc.curveTo(cx - r, cy + k, cx - r, cy);
      mc.curveTo(cx - r, cy - k, cx - d, cy - d);
      mc.curveTo(cx - k, cy - r, cx, cy - r);
      mc.curveTo(cx + k, cy - r, cx + d, cy - d);
      mc.curveTo(cx + r, cy - k, cx + r, cy);
      mc.moveTo(cx, cy - 5);
      mc.lineTo(cx, cy);
      mc.lineTo(cx + 4, cy + 2);
   }
   else if(name == "link")
   {
      var i = 0;
      while(i < 4)
      {
         rect(mc, x + 1 + i * 5, y + 15 - i * 4, 3, 3 + i * 4);
         i++;
      }
   }
   else if(name == "signaloff")
   {
      var j = 0;
      while(j < 4)
      {
         mc.lineStyle(1.6, color, j < 2 ? 100 : 40);
         rect(mc, x + 1 + j * 5, y + 15 - j * 4, 3, 3 + j * 4);
         j++;
      }
      mc.lineStyle(1.6, color, 100);
      mc.moveTo(x + 1.5, y + 2.5);
      mc.lineTo(x + 7, y + 8);
      mc.moveTo(x + 7, y + 2.5);
      mc.lineTo(x + 1.5, y + 8);
   }
   else if(name == "left")
   {
      mc.moveTo(x + 9, y + 2);
      mc.lineTo(x + 2, y + 2);
      mc.lineTo(x + 2, y + 18);
      mc.lineTo(x + 9, y + 18);
      mc.moveTo(x + 7, y + 10);
      mc.lineTo(x + 19, y + 10);
      mc.moveTo(x + 15, y + 6);
      mc.lineTo(x + 19, y + 10);
      mc.lineTo(x + 15, y + 14);
   }
   else if(name == "resync")
   {
      noticeArc(mc, x + 10, y + 10, 7.5, -20, -160);
      noticeArc(mc, x + 10, y + 10, 7.5, 160, 20);
      mc.moveTo(x + 13.7, y + 7.1);
      mc.lineTo(x + 17.05, y + 7.43);
      mc.lineTo(x + 17.9, y + 4.1);
      mc.moveTo(x + 6.3, y + 12.9);
      mc.lineTo(x + 2.95, y + 12.57);
      mc.lineTo(x + 2.1, y + 15.9);
   }
   else if(name == "mako")
   {
      noticeArc(mc, x + 10, y + 10, 8.5, 0, 360);
      noticeArc(mc, x + 10, y + 10, 2.3, 0, 360);
      mc.moveTo(x + 1.5, y + 10);
      mc.lineTo(x + 7.7, y + 10);
      mc.moveTo(x + 12.3, y + 10);
      mc.lineTo(x + 18.5, y + 10);
      mc.moveTo(x + 10, y + 12.3);
      mc.lineTo(x + 10, y + 18.5);
   }
   else if(name == "info")
   {
      var ri = 8.5;
      var ix = x + 10;
      var iy = y + 10;
      var ik = ri * 0.4142;
      var id = ri * 0.7071;
      mc.moveTo(ix + ri, iy);
      mc.curveTo(ix + ri, iy + ik, ix + id, iy + id);
      mc.curveTo(ix + ik, iy + ri, ix, iy + ri);
      mc.curveTo(ix - ik, iy + ri, ix - id, iy + id);
      mc.curveTo(ix - ri, iy + ik, ix - ri, iy);
      mc.curveTo(ix - ri, iy - ik, ix - id, iy - id);
      mc.curveTo(ix - ik, iy - ri, ix, iy - ri);
      mc.curveTo(ix + ik, iy - ri, ix + id, iy - id);
      mc.curveTo(ix + ri, iy - ik, ix + ri, iy);
      mc.moveTo(ix, y + 6);
      mc.lineTo(ix, y + 6.4);
      mc.moveTo(ix, y + 8.9);
      mc.lineTo(ix, y + 13.8);
   }
   else
   {
      mc.moveTo(x + 10, y + 2);
      mc.lineTo(x + 19, y + 17);
      mc.lineTo(x + 1, y + 17);
      mc.lineTo(x + 10, y + 2);
      mc.moveTo(x + 10, y + 8.3);
      mc.lineTo(x + 10, y + 11.6);
      mc.moveTo(x + 10, y + 13.9);
      mc.lineTo(x + 10, y + 14.3);
   }
   return mc;
}

var ICON_CHAR = String.fromCharCode(0xE000);
function noticeNames(s)
{
   var out = "";
   var names = [];
   var icons = [];
   var open = undefined;
   var i = 0;
   while(i < s.length)
   {
      var c = s.charCodeAt(i);
      var close = c == 5 ? s.indexOf(String.fromCharCode(6), i) : -1;
      if(close > i)
      {
         var icon = s.substring(i + 1, close).split(" ");
         icons.push({tex:icon[0], px:Number(icon[1])});
         out += ICON_CHAR;
         i = close;
      }
      else if(c == 1 || c == 2 || c == 4)
      {
         open = {begin:out.length, color:c == 1 ? NAME_GOLD : c == 2 ? NAME_GREEN : NAME_BLUE};
      }
      else if(c == 5 || c == 6)
      {
      }
      else if(c == 3)
      {
         if(open != undefined)
         {
            open.end = out.length;
            names.push(open);
            open = undefined;
         }
      }
      else
      {
         out += s.charAt(i);
      }
      i++;
   }
   return {text:out, names:names, icons:icons};
}

var CAP_HEIGHT = 0.68;
function iconsPut(tf, icons, size, textSize)
{
   tf._y = 0;
   if(icons.length == 0)
   {
      return;
   }
   var ascent = tf.getLineMetrics(0).ascent;
   var parts = tf.htmlText.split(ICON_CHAR);
   var out = parts[0];
   var k = 1;
   while(k < parts.length)
   {
      var icon = k - 1 < icons.length ? icons[k - 1] : {tex:"", px:0};
      var up = (CAP_HEIGHT * textSize - size) / 2;
      var vspace = Math.round(up * icon.px / size);
      out += "<img src='img://" + icon.tex + "' width='" + size + "' height='" + size + "' vspace='" + vspace + "' valign='top'/>" + parts[k];
      k++;
   }
   tf.htmlText = out;
   tf._y = ascent - tf.getLineMetrics(0).ascent;
   iconsPuts++;
}
var iconsPuts = 0;

var noticeLow = false;
var noticeUnits = ["# second", "# seconds"];
function notice(icon, heading, line, hint, centre, viewLeft, viewTop, viewRight, viewBottom, clockMs, countMs, low, units)
{
   if(units != undefined && units.indexOf("\n") > 0)
   {
      noticeUnits = units.split("\n");
   }
   noticeLow = low == true;
   var same = noticeArgs != undefined && noticeArgs.heading == heading && noticeArgs.centre == (centre == true) && _root.noticeMC._visible == true &&
              (noticeFade == undefined || !noticeFade.gone);
   noticeArgs = {icon:icon, heading:heading, line:line, hint:hint, centre:centre == true};
   noticeClockStart = clockMs != undefined && clockMs >= 0 ? getTimer() - clockMs : undefined;
   noticeCountEnd = countMs != undefined && countMs >= 0 ? getTimer() + countMs : undefined;
   noticeClockShown = -1;
   if(viewRight > viewLeft && viewBottom > viewTop)
   {
      noticeView = {left:viewLeft, top:viewTop, right:viewRight, bottom:viewBottom};
   }
   else
   {
      noticeView = {left:0, top:0, right:STAGE_W, bottom:720};
   }
   if(!same)
   {
      noticeWidth = 0;
   }
   noticeCentre = centre == true;
   noticeDraw(!same);
}

function noticeClockSeconds()
{
   if(noticeCountEnd != undefined)
   {
      return Math.max(0, Math.ceil((noticeCountEnd - getTimer()) / 1000));
   }
   if(noticeClockStart != undefined)
   {
      return Math.max(0, Math.floor((getTimer() - noticeClockStart) / 1000));
   }
   return -1;
}

function noticeClockText()
{
   var s = noticeClockSeconds();
   if(s < 0)
   {
      return "";
   }
   noticeClockShown = s;
   if(noticeCountEnd != undefined)
   {
      return noticeUnits[s == 1 ? 0 : 1].split("#").join(String(s));
   }
   var sec = s % 60;
   return Math.floor(s / 60) + ":" + (sec < 10 ? "0" : "") + sec;
}

var NOTICE_ICONS = ["eye", "pause", "away", "link", "signaloff", "left", "resync", "mako", "info", "warn"];
var noticeBuilds = 0;
function noticeBuild()
{
   var mc = _root.createEmptyMovieClip("noticeMC", 7);
   noticeBuilds++;
   var shade = mc.createEmptyMovieClip("shade", 1);
   shade.beginGradientFill("radial", [0x000000, 0x000000], [60, 0], [0, 255], {matrixType:"box", x:0, y:0, w:100, h:100, r:0});
   rect(shade, 0, 0, 100, 100);
   shade.endFill();
   var hm = {matrixType:"box", x:0, y:0, w:260, h:1, r:0};
   var lineC = mc.createEmptyMovieClip("lineC", 2);
   lineC.beginGradientFill("linear", [NOTICE_ACCENT, NOTICE_ACCENT, NOTICE_ACCENT], [0, 70, 0], [0, 128, 255], hm);
   rect(lineC, 0, 0, 260, 1);
   lineC.endFill();
   var lineR = mc.createEmptyMovieClip("lineR", 4);
   lineR.beginGradientFill("linear", [NOTICE_ACCENT, NOTICE_ACCENT], [0, 70], [0, 255], hm);
   rect(lineR, 0, 0, 260, 1);
   lineR.endFill();
   var icons = mc.createEmptyMovieClip("icons", 5);
   var i = 0;
   while(i < NOTICE_ICONS.length)
   {
      var icon = icons.createEmptyMovieClip(NOTICE_ICONS[i], i + 1);
      noticeIcon(icon, 1, NOTICE_ICONS[i], 0, 0, NOTICE_ACCENT);
      icon._visible = false;
      i++;
   }
   shadowed(mc, "BioMassText", 10, 0, 0, "", 13, NOTICE_HEADING, undefined, 2);
   shadowed(mc, "MyriadText", 20, 0, 0, "", 15, NOTICE_LINE);
   shadowed(mc, "MyriadText", 30, 0, 0, "", 13, NOTICE_HINT);
   mc._visible = false;
   mc._alpha = 0;
}

var noticeTextW = 0;
function noticeText(t, x, y, s, size, color, align, spacing)
{
   var parsed = noticeNames(s);
   var f = new TextFormat();
   f.size = size;
   f.color = color;
   var under = new TextFormat();
   under.size = size;
   under.color = 0x000000;
   if(spacing != undefined)
   {
      f.letterSpacing = spacing;
      under.letterSpacing = spacing;
   }
   t.t1.tf.html = true;
   t.tf.html = true;
   t.t1.tf.text = parsed.text;
   t.t1.tf.setTextFormat(under);
   t.tf.text = parsed.text;
   t.tf.setTextFormat(f);
   var i = 0;
   while(i < parsed.names.length)
   {
      var nf = new TextFormat();
      nf.color = parsed.names[i].color;
      t.tf.setTextFormat(parsed.names[i].begin, parsed.names[i].end, nf);
      i++;
   }
   iconsPut(t.t1.tf, parsed.icons, Math.round(size * 1.5), size);
   iconsPut(t.tf, parsed.icons, Math.round(size * 1.5), size);
   noticeTextW = t.tf.textWidth;
   t._x = align == 1 ? x - noticeTextW / 2 - 2 : align == 2 ? x - noticeTextW - 2 : x;
   t._y = y;
   t._visible = true;
   return t;
}

function noticeLayout()
{
   var mc = _root.noticeMC;
   var a = noticeArgs;
   var v = noticeView;
   var centre = noticeCentre;
   var align = centre ? 1 : 2;
   var x = centre ? (v.left + v.right) / 2 : v.right - 40;
   var y = centre ? (noticeLow ? v.top + (v.bottom - v.top) * 0.66 : (v.top + v.bottom) / 2 - 150) : v.top + 44;
   var title = noticeText(mc.s10, 0, y, a.heading, 13, NOTICE_HEADING, 0, 2);
   var titleW = noticeTextW;
   var rowW = 30 + titleW;
   var rowLeft = align == 1 ? x - rowW / 2 : x - rowW;
   title._x = rowLeft + 30;
   var shownIcon = "warn";
   var i = 0;
   while(i < NOTICE_ICONS.length)
   {
      if(NOTICE_ICONS[i] == a.icon)
      {
         shownIcon = a.icon;
      }
      i++;
   }
   i = 0;
   while(i < NOTICE_ICONS.length)
   {
      var icon = mc.icons[NOTICE_ICONS[i]];
      icon._visible = NOTICE_ICONS[i] == shownIcon;
      icon._x = rowLeft;
      icon._y = y - 1;
      i++;
   }
   var lineY = y + 26;
   var widest = rowW;
   mc.lineC._visible = align == 1;
   mc.lineR._visible = align != 1;
   var hair = align == 1 ? mc.lineC : mc.lineR;
   hair._x = align == 1 ? x - 130 : x - 260;
   hair._y = lineY - 8;
   noticeWidth = 0;
   var bottom = lineY;
   var clock = noticeClockText();
   var line = a.line.indexOf("{n}") >= 0 ? a.line.split("{n}").join(clock) : a.line + clock;
   if(line != "")
   {
      noticeText(mc.s20, x, lineY, line, 15, NOTICE_LINE, align);
      noticeWidth = noticeTextW;
      widest = Math.max(widest, noticeTextW);
      bottom = lineY + 20;
   }
   else
   {
      mc.s20._visible = false;
   }
   if(a.hint != "")
   {
      noticeText(mc.s30, x, bottom + 2, a.hint, 13, NOTICE_HINT, align);
      widest = Math.max(widest, noticeTextW);
      bottom += 20;
   }
   else
   {
      mc.s30._visible = false;
   }
   var shadeW = widest + 160;
   var shadeH = bottom - y + 70;
   mc.shade._x = align == 1 ? x - shadeW / 2 : x - shadeW + 60;
   mc.shade._y = y - 35;
   mc.shade._xscale = shadeW;
   mc.shade._yscale = shadeH;
   mc.shade._alpha = 100;
}

function noticeDraw(fade)
{
   if(_root.noticeMC == undefined)
   {
      noticeBuild();
   }
   var mc = _root.noticeMC;
   var alpha = mc._visible ? mc._alpha : 0;
   noticeLayout();
   mc._visible = true;
   var top = 100;
   if(fade)
   {
      mc._alpha = 0;
      noticeFade = {from:0, to:top, start:getTimer(), ms:300, gone:false};
   }
   else
   {
      mc._alpha = noticeFade != undefined && !noticeFade.gone ? alpha : top;
      if(noticeFade != undefined && !noticeFade.gone)
      {
         noticeFade.to = top;
      }
   }
}

function unnotice()
{
   noticeArgs = undefined;
   noticeClockStart = undefined;
   noticeCountEnd = undefined;
   if(_root.noticeMC._visible == true)
   {
      noticeFade = {from:_root.noticeMC._alpha, to:0, start:getTimer(), ms:300, gone:true};
   }
}

function noticeTick()
{
   var now = getTimer();
   if(noticeArgs != undefined && (noticeClockStart != undefined || noticeCountEnd != undefined) && _root.noticeMC._visible == true &&
      noticeClockSeconds() != noticeClockShown)
   {
      noticeLayout();
   }
   if(noticeFade == undefined || _root.noticeMC == undefined)
   {
      return undefined;
   }
   var k = Math.min(1, (now - noticeFade.start) / noticeFade.ms);
   _root.noticeMC._alpha = noticeFade.from + (noticeFade.to - noticeFade.from) * k;
   if(k >= 1)
   {
      if(noticeFade.gone)
      {
         _root.noticeMC._visible = false;
      }
      noticeFade = undefined;
   }
}

var choosingDot = undefined;

function choosingBuild()
{
   var mc = _root.createEmptyMovieClip("choosingMC", 8);
   overlayBuilds.choosing++;
   var shade = mc.createEmptyMovieClip("shade", 1);
   var m = {matrixType:"box", x:440, y:600, w:400, h:112, r:0};
   shade.beginGradientFill("radial", [0x000000, 0x000000], [42, 0], [0, 255], m);
   rect(shade, 440, 600, 400, 112);
   shade.endFill();
   shadowed(mc, "MyriadText", 10, 0, 684, "", 15, CHOOSING);
   mc.dotGold = dot(mc, 2, 0, 0, 3.5, NAME_GOLD);
   mc.dotGreen = dot(mc, 3, 0, 0, 3.5, NAME_GREEN);
   mc.dotBlue = dot(mc, 4, 0, 0, 3.5, NAME_BLUE);
   mc._visible = false;
}

function choosing(text)
{
   if(_root.choosingMC == undefined)
   {
      choosingBuild();
   }
   var mc = _root.choosingMC;
   var parsed = noticeNames(text);
   var lead = undefined;
   if(parsed.text.charCodeAt(0) == 0x25CF && parsed.names.length > 0 && parsed.names[0].begin == 0)
   {
      lead = parsed.names.shift().color;
      parsed.text = parsed.text.substr(2);
      var j = 0;
      while(j < parsed.names.length)
      {
         parsed.names[j].begin -= 2;
         parsed.names[j].end -= 2;
         j++;
      }
   }
   var t = mc.s10;
   t.t1.tf.html = true;
   t.t2.tf.html = true;
   labelSet(t.t1, parsed.text, 15, 0x000000);
   labelSet(t.t2, parsed.text, 15, CHOOSING);
   var i = 0;
   while(i < parsed.names.length)
   {
      var f = new TextFormat();
      f.color = parsed.names[i].color;
      t.tf.setTextFormat(parsed.names[i].begin, parsed.names[i].end, f);
      i++;
   }
   iconsPut(t.t1.tf, parsed.icons, 22, 15);
   iconsPut(t.tf, parsed.icons, 22, 15);
   var indent = lead == undefined ? 0 : 17;
   var width = t.tf.textWidth + indent;
   t._x = 640 - width / 2 + indent;
   choosingDot = lead == NAME_GOLD ? mc.dotGold : lead == NAME_GREEN ? mc.dotGreen : lead == NAME_BLUE ? mc.dotBlue : undefined;
   mc.dotGold._visible = choosingDot == mc.dotGold;
   mc.dotGreen._visible = choosingDot == mc.dotGreen;
   mc.dotBlue._visible = choosingDot == mc.dotBlue;
   if(choosingDot != undefined)
   {
      choosingDot._x = 640 - width / 2 + 4;
      choosingDot._y = 694;
   }
   mc._visible = true;
   fadeIn(mc);
}

function choosingBar(percent, color)
{
   var mc = _root.choosingMC;
   if(mc == undefined || (percent < 0 && mc.bar == undefined))
   {
      return undefined;
   }
   if(mc.bar == undefined)
   {
      var back = mc.createEmptyMovieClip("barBack", 20);
      back.beginFill(0x000000, 60);
      rect(back, 580, 709, 120, 3);
      back.endFill();
      var bar = mc.createEmptyMovieClip("bar", 21);
      bar.beginFill(0xFFFFFF, 100);
      rect(bar, 0, 0, 120, 3);
      bar.endFill();
      bar._x = 580;
      bar._y = 709;
      mc.barColor = new Color(bar);
   }
   mc.bar._visible = percent >= 0;
   mc.barBack._visible = percent >= 0;
   if(percent >= 0)
   {
      mc.bar._xscale = percent;
      mc.barColor.setRGB(color);
   }
}

function unchoosing()
{
   choosingDot = undefined;
   if(_root.choosingMC != undefined)
   {
      _root.choosingMC._visible = false;
   }
}

function clear()
{
   hide();
   unbrand();
   unlockbar();
   unchip();
   unnotice();
   if(_root.noticeMC != undefined)
   {
      _root.noticeMC._visible = false;
   }
   noticeFade = undefined;
   unchoosing();
}

function fadeIn(mc)
{
   mc._alpha = 0;
   var j = 0;
   while(j < fading.length)
   {
      if(fading[j] == mc)
      {
         return undefined;
      }
      j++;
   }
   fading.push(mc);
}

function edit(index, text, maxChars)
{
   endEdit();
   var ui = _root.ui;
   if(ui == undefined || index >= rowY.length)
   {
      return undefined;
   }
   values[index]._visible = false;
   var width = freeRight - 28 - valueX;
   if(ui.editField == undefined)
   {
      ui.createEmptyMovieClip("editFrame", 900);
      ui.attachMovie("MyriadInput", "editField", 901);
      overlayBuilds.edit++;
   }
   var frame = ui.editFrame;
   frame.clear();
   frame.lineStyle(1, ORANGE, 100);
   frame.beginFill(EDIT_FILL, 80);
   rect(frame, valueX - 8, rowY[index] - 3, width + 8, 28);
   frame.endFill();
   frame._visible = true;
   var field = ui.editField;
   field._x = valueX;
   field._y = rowY[index];
   field._visible = true;
   field.tf._width = width - 8;
   field.tf.maxChars = maxChars == undefined ? 64 : maxChars;
   field.tf.text = text;
   var f = new TextFormat();
   f.size = 16;
   f.color = 0xFFE2C6;
   field.tf.setTextFormat(f);
   field.tf.setNewTextFormat(f);
   editOn = true;
   editState = "editing";
   editText = text;
   fscommand(String.fromCharCode(12), "Yes");
   Selection.setFocus(field.tf);
   Selection.setSelection(text.length, text.length);
   Key.addListener(editKeys);
}

function endEdit()
{
   if(!editOn)
   {
      return undefined;
   }
   editOn = false;
   Key.removeListener(editKeys);
   fscommand(String.fromCharCode(12), "No");
   Selection.setFocus(null);
   _root.ui.editField._visible = false;
   _root.ui.editFrame._visible = false;
}

editKeys.onKeyDown = function()
{
   var code = Key.getCode();
   if(code == 13)
   {
      editText = _root.ui.editField.tf.text;
      endEdit();
      editState = "done";
   }
   else if(code == 27)
   {
      endEdit();
      editState = "cancel";
   }
   else if(code == 86 && Key.isDown(17))
   {
      editPaste = true;
   }
};

function editInsert(text)
{
   if(!editOn)
   {
      return undefined;
   }
   var tf = _root.ui.editField.tf;
   var from = Selection.getBeginIndex();
   var to = Selection.getEndIndex();
   if(from < 0 || to < from)
   {
      from = tf.text.length;
      to = from;
   }
   var room = tf.maxChars - (tf.text.length - (to - from));
   if(room < text.length)
   {
      text = text.substr(0, Math.max(0, room));
   }
   tf.text = tf.text.substr(0, from) + text + tf.text.substr(to);
   Selection.setFocus(tf);
   Selection.setSelection(from + text.length, from + text.length);
}

_root.onEnterFrame = function()
{
   ticks++;
   var j = fading.length - 1;
   while(j >= 0)
   {
      var top = fading[j].fadeTo == undefined ? 100 : fading[j].fadeTo;
      fading[j]._alpha = Math.min(top, fading[j]._alpha + 100 / 18);
      if(fading[j]._alpha >= top || fading[j]._parent == undefined)
      {
         fading.splice(j,1);
      }
      j--;
   }
   noticeTick();
   var a = 55 + 45 * Math.cos(ticks / 7);
   if(choosingDot != undefined)
   {
      choosingDot._alpha = a;
   }
   var i = 0;
   while(i < pulse.length)
   {
      pulse[i]._alpha = a;
      i++;
   }
};
