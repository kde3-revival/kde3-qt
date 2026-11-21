// Runtime platform: QTextEngine's shaping (HarfBuzz, text engine stage 4,
// with the word cache of qfontengine_ft.cpp) against a direct hb_shape()
// of each item with the engine's HarfBuzz font. Wayland only:
//   QT3_PLATFORM=wayland rthb
// For every font and string and every item: the glyph ids and the exact
// advances and offsets (26.6; QScriptItem::fixedPositions, or the integer
// advances of an integer mode font) must be HarfBuzz's for the whole item
// (the string as context, the features of the font: HarfBuzz's defaults,
// no kerning and ligatures for fixed pitch fonts). Prints the items that
// differ, per script how many items are fractional, and PASS/FAIL. The
// exact pen position is snapped to the integer one at spaces, as Qt does.
#include <qapplication.h>
#include <qfont.h>
#include <private/qfontdata_p.h>
#include <private/qtextengine_p.h>
#include <private/qfontengine_p.h>
#include <hb.h>
#include <stdio.h>
#include <string.h>

// access to QFont::d (as tests/textcheck)
template <typename Tag> struct Member { static typename Tag::type ptr; };
template <typename Tag> typename Tag::type Member<Tag>::ptr;
template <typename Tag, typename Tag::type p> struct StoreMember {
    StoreMember() { Member<Tag>::ptr = p; }
    static StoreMember instance;
};
template <typename Tag, typename Tag::type p> StoreMember<Tag, p> StoreMember<Tag, p>::instance;
struct FontD { typedef QFontPrivate *QFont::*type; };
template struct StoreMember<FontD, &QFont::d>;

static const struct { const char *script, *utf8; bool simple; } samples[] = {
    { "latin", "The quick brown fox jumps over the lazy dog, AV To Wa ff fi fl 0123", TRUE },
    { "latin-long", "Typography: \"Quoted\" (parens) [brackets] {braces} -- en-dash, 1/2 + 3*4 = 13.5%; "
		    "office affluent fjord Yves T.V. L'Atelier P.J. Harvey, W. Va. AVATAR Kafka 'single' "
		    "f.f. ff-ff ffi ffl #hash @at ~tilde ^caret _under | pipe \\ back ~$100.00 \xc2\xa9 "
		    "\xc3\x86sop \xc5\x92uvre na\xc3\xafve r\xc3\xa9sum\xc3\xa9 \xc5\x81\xc3\xb3" "d\xc5\xba", TRUE },
    { "times", "12:30 10:45:59 3x4 x 2*3 1.5 fi ffi ... --> <-- !== Wx: (12:00) [7:15]", TRUE },
    { "romanian", "Ştiinţă şi ţară: ăâîșț ĂÂÎȘȚ, „ghilimele” – liniuță", TRUE },
    { "polish", "Zażółć gęślą jaźń ĄĘŁŃÓŚŹŻ", TRUE },
    { "greek", "Ξεσκεπάζω την ψυχοφθόρα βδελυγμία", TRUE },
    { "cyrillic", "Съешь же ещё этих мягких французских булок", TRUE },
    { "hebrew", "דג סקרן שט בים מאוכזב ולפתע מצא חברה", FALSE },
    { "arabic", "نص حكيم له سر قاطع وذو شأن عظيم", FALSE },
    { "devanagari", "ऋषियों को सताने वाले दुष्ट राक्षसों", FALSE },
};

static const struct { const char *family; int px; } fonts[] = {
    { "Liberation Sans", 13 }, { "Liberation Serif", 16 }, { "Liberation Mono", 12 },
    { "Noto Sans", 11 }, { "Noto Sans", 20 }, { "DejaVu Sans", 13 },
    { "Cantarell", 15 }, { "DejaVu Sans Mono", 13 }, { "Liberation Sans", 17 },
    { "Adwaita Sans", 14 }, { "Adwaita Mono", 13 },
};

int main( int argc, char **argv )
{
    QApplication app( argc, argv );
    int fails = 0;
    for ( unsigned s = 0; s < sizeof(samples) / sizeof(samples[0]); ++s ) {
	int items = 0, same = 0, fractional = 0;
	for ( unsigned f = 0; f < sizeof(fonts) / sizeof(fonts[0]); ++f ) {
	    QFont font( fonts[f].family );
	    font.setPixelSize( fonts[f].px );
	    QString str = QString::fromUtf8( samples[s].utf8 );
	    for ( int pass = 0; pass < 2; ++pass ) {
		// twice: the second time the words come from the cache
		QTextEngine engine( str, font.*Member<FontD>::ptr );
		engine.itemize( QTextEngine::Full | QTextEngine::SingleLine );
		for ( int i = 0; i < engine.items.size(); ++i ) {
		    engine.shape( i );
		    QScriptItem &si = engine.items[i];
		    if ( !si.fontEngine || si.fontEngine->type() != QFontEngine::Freetype || si.isSpace )
			continue;
		    QFontEngineFT *fe = (QFontEngineFT *)si.fontEngine;
		    const int len = engine.length( i );
		    glyph_t *qg = engine.glyphs( &si );
		    advance_t *qa = engine.advances( &si );
		    qoffset_t *qo = engine.offsets( &si );
		    qfixedpos_t *qf = engine.fixedPositions( &si );
		    const bool rtl = si.analysis.bidiLevel % 2;

		    hb_buffer_t *buf = hb_buffer_create();
		    hb_buffer_add_utf16( buf, (const uint16_t *)str.unicode(), str.length(),
					 si.position, len );
		    hb_buffer_set_direction( buf, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR );
		    hb_buffer_guess_segment_properties( buf );
		    int flags = HB_BUFFER_FLAG_DEFAULT;
		    if ( si.position == 0 )
			flags |= HB_BUFFER_FLAG_BOT;
		    if ( si.position + len == (int)str.length() )
			flags |= HB_BUFFER_FLAG_EOT;
		    hb_buffer_set_flags( buf, (hb_buffer_flags_t)flags );
		    hb_feature_t feats[5];
		    const char *names[5] = { "-kern", "-liga", "-clig", "-calt", "-dlig" };
		    for ( int k = 0; k < 5; ++k )
			hb_feature_from_string( names[k], -1, &feats[k] );
		    hb_shape( fe->hbFont(), buf, feats, fe->fixedPitch() ? 5 : 0 );
		    if ( rtl )
			hb_buffer_reverse( buf );	// Qt: logical order
		    unsigned n;
		    hb_glyph_info_t *info = hb_buffer_get_glyph_infos( buf, &n );
		    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions( buf, &n );
		    ++items;
		    fractional += si.fixedPositions;
		    // Qt snaps the exact pen position to the integer one at
		    // spaces (qt_hb_advance()): the same on HarfBuzz's advances
		    if ( si.fixedPositions ) {
			int pen = 0, ipen = 0, prevSpace = -1;
			for ( unsigned v = 0; v < n; ++v ) {
			    const unsigned k = rtl ? n - 1 - v : v;
			    const bool sp = str[(int)info[k].cluster].unicode() == 0x20;
			    if ( prevSpace >= 0 && ( sp || prevSpace ) ) {
				pos[rtl ? k + 1 : k - 1].x_advance += ipen * 64 - pen;
				pen = ipen * 64;
			    }
			    prevSpace = sp;
			    pen += pos[k].x_advance;
			    ipen = ( pen + 32 ) >> 6;
			}
		    }
		    bool eq = (int)n == si.num_glyphs;
		    for ( unsigned k = 0; eq && k < n; ++k ) {
			int adv = pos[k].x_advance, xo = pos[k].x_offset, yo = -pos[k].y_offset;
			if ( !si.fixedPositions ) {
			    adv = ( adv + 32 ) & -64;
			    xo = ( xo + 32 ) & -64;
			    yo = ( yo + 32 ) & -64;
			}
			eq = info[k].codepoint == qg[k]
			     && ( si.fixedPositions ? qf[k].advance == adv && qf[k].x == xo && qf[k].y == yo
				  : qa[k] * 64 == adv && qo[k].x * 64 == xo && qo[k].y * 64 == yo );
		    }
		    same += eq;
		    if ( !eq ) {
			++fails;
			printf( "DIFF %s %s %dpx pass %d item %d: qt", samples[s].script, fonts[f].family,
				fonts[f].px, pass, i );
			for ( int k = 0; k < si.num_glyphs; ++k )
			    printf( " %u/%d", qg[k], si.fixedPositions ? qf[k].advance : qa[k] * 64 );
			printf( " | hb" );
			for ( unsigned k = 0; k < n; ++k )
			    printf( " %u/%d", info[k].codepoint, pos[k].x_advance );
			printf( "\n" );
		    }
		    hb_buffer_destroy( buf );
		}
	    }
	}
	printf( "%-10s %3d items, %3d the same as HarfBuzz, %3d with fractional positions\n",
		samples[s].script, items, same, fractional );
    }
    printf( "%s\n", fails ? "FAIL" : "PASS" );
    return fails ? 1 : 0;
}
