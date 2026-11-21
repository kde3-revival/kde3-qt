// Runtime platform, step 5: the HarfBuzz font of the Wayland FreeType
// engine (QFontEngineFT::hbFont(), stage 4 of the text plan, "identity
// mode") against Qt's own shaping of the same text.  Wayland only:
//   QT3_PLATFORM=wayland rthb
// For every font and string: Qt's glyphs and advances (QTextEngine, the
// shapers of Qt 3) and HarfBuzz's (hb_shape with the engine's character
// map and integer advances; kern, liga, clig, calt off).  Prints per
// script the items whose glyph ids or advances differ ("same" must be all
// for the simple scripts), then how many advances kerning would change
// (HarfBuzz with kern on; the 26.6 positions a fractional layout would
// get).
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
};

int main( int argc, char **argv )
{
    QApplication app( argc, argv );
    int fails = 0, kernItems = 0, kernAdv = 0, kernTotal = 0;
    for ( unsigned s = 0; s < sizeof(samples) / sizeof(samples[0]); ++s ) {
	int items = 0, same = 0;
	for ( unsigned f = 0; f < sizeof(fonts) / sizeof(fonts[0]); ++f ) {
	    QFont font( fonts[f].family );
	    font.setPixelSize( fonts[f].px );
	    QString str = QString::fromUtf8( samples[s].utf8 );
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
		const bool rtl = si.analysis.bidiLevel % 2;

		for ( int kern = 0; kern < 2; ++kern ) {
		    hb_buffer_t *buf = hb_buffer_create();
		    hb_buffer_add_utf16( buf, (const uint16_t *)str.unicode(), str.length(),
					 si.position, len );
		    hb_buffer_set_direction( buf, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR );
		    hb_buffer_guess_segment_properties( buf );
		    hb_feature_t feats[4];
		    hb_feature_from_string( kern ? "kern" : "-kern", -1, &feats[0] );
		    hb_feature_from_string( "-liga", -1, &feats[1] );
		    hb_feature_from_string( "-clig", -1, &feats[2] );
		    hb_feature_from_string( "-calt", -1, &feats[3] );
		    hb_shape( fe->hbFont(), buf, feats, 4 );
		    unsigned n;
		    hb_glyph_info_t *info = hb_buffer_get_glyph_infos( buf, &n );
		    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions( buf, &n );
		    if ( !kern ) {
			++items;
			// HarfBuzz gives visual order for RTL; Qt logical order
			bool eq = (int)n == si.num_glyphs;
			for ( unsigned k = 0; eq && k < n; ++k ) {
			    const unsigned q = rtl ? n - 1 - k : k;
			    eq = info[k].codepoint == qg[q] && pos[k].x_advance == qa[q] * 64;
			}
			same += eq;
			if ( !eq && samples[s].simple ) {
			    ++fails;
			    printf( "DIFF %s %s %dpx item %d: qt", samples[s].script, fonts[f].family,
				    fonts[f].px, i );
			    for ( int k = 0; k < si.num_glyphs; ++k )
				printf( " %u/%d", qg[k], qa[k] );
			    printf( " | hb" );
			    for ( unsigned k = 0; k < n; ++k )
				printf( " %u/%d", info[k].codepoint, pos[k].x_advance );
			    printf( "\n" );
			}
		    } else if ( samples[s].simple && (int)n == si.num_glyphs ) {
			int changed = 0;
			for ( unsigned k = 0; k < n; ++k )
			    changed += pos[k].x_advance != qa[k] * 64;
			kernItems += changed > 0;
			kernAdv += changed;
			kernTotal += n;
		    }
		    hb_buffer_destroy( buf );
		}
	    }
	}
	printf( "%-10s %3d items, %3d with the same glyphs and advances%s\n", samples[s].script,
		items, same, samples[s].simple ? "" : " (complex script: Qt's own shaper, information)" );
    }
    printf( "kerning on: %d of %d advances change, in %d items\n", kernAdv, kernTotal, kernItems );
    printf( "%s\n", fails ? "FAIL" : "PASS" );
    return fails ? 1 : 0;
}
