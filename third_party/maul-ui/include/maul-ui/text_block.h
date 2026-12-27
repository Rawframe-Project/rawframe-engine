// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Text blocks: UTF-8 text the text service lays out as a node's host
// content. A node whose host key is a block's key, and whose content is
// the host's, is measured by muiMeasureText and painted by muiPaintText in
// its computed text style: lines broken where Unicode allows (UAX
// #14), runs ordered by the Unicode bidirectional algorithm (UAX #9),
// glyphs shaped by HarfBuzz. White space is kept as written, line breaks
// in the text end lines, and spaces ending a wrapped line hang past it.

#ifndef MAUL_UI_TEXT_BLOCK_H
#define MAUL_UI_TEXT_BLOCK_H

#include "maul-ui/access.h"
#include "maul-ui/base.h"
#include "maul-ui/context.h"
#include "maul-ui/draw.h"
#include "maul-ui/font.h"
#include "maul-ui/layout.h"
#include "maul-ui/style.h"
#include "maul-ui/text.h"
#include "maul-ui/text_style.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A text block, in the shape of every id.
    typedef struct muiTextBlockId
    {
        uint32_t index1;
        uint32_t generation;
    } muiTextBlockId;

    // What muiMeasureText and muiPaintText take as their user pointer:
    // the service whose blocks the host keys name, and the context whose
    // nodes' text style they read.
    typedef struct muiTextHost
    {
        muiTextService* service;
        const muiContext* context;
    } muiTextHost;

    // How a text block is made. Build it with muiDefaultTextBlockDef.
    typedef struct muiTextBlockDef
    {
        uint32_t cookie;
        // UTF-8 text, copied; an ill-formed sequence is laid out as one
        // U+FFFD for each maximal subpart, as browsers decode it. May be
        // NULL when length is 0.
        const char* text;
        // Its length in bytes, at most MUI_MAX_TEXT_BYTES.
        size_t length;
    } muiTextBlockDef;

    /// Returns the default text block def: no text.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API muiTextBlockDef muiDefaultTextBlockDef(void);

    /// Creates a text block holding a copy of a def's text.
    ///
    /// @param service  The service.
    /// @param def      The block: a valid cookie and its text.
    /// @param blockOut Receives the block's id. The null id on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument, a bad
    ///         cookie or text NULL with a length; `mui_errorLimit` for a length
    ///         past MUI_MAX_TEXT_BYTES; `mui_errorCapacity` when the service's limit of blocks is
    ///         reached or memory runs out; `mui_errorBusy` while the service
    ///         is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiCreateTextBlock(muiTextService* service,
                                                       const muiTextBlockDef* def,
                                                       muiTextBlockId* blockOut);

    /// Destroys a text block.
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service or the null
    ///         id; `mui_errorStale` for a block that is gone; `mui_errorBusy`
    ///         while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiDestroyTextBlock(muiTextService* service,
                                                        muiTextBlockId blockId);

    /// Replaces a block's text with a copy of other UTF-8 text. Nodes that
    /// show it are measured again once the host calls
    /// muiNode_MarkContentChanged for them.
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @param text     The text; may be NULL when length is 0.
    /// @param length   Its length in bytes, at most MUI_MAX_TEXT_BYTES.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service, the null
    ///         id or a NULL text with a length; `mui_errorLimit` for a length
    ///         past MUI_MAX_TEXT_BYTES; `mui_errorStale` for a block that is
    ///         gone; `mui_errorCapacity` when memory runs out, which keeps the
    ///         old text; `mui_errorBusy` while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_SetText(muiTextService* service,
                                                         muiTextBlockId blockId, const char* text,
                                                         size_t length);

    /// Replaces the bytes of a block's text from start up to end with a
    /// text, as editing does; its nodes are measured and painted anew
    /// once marked changed. Offsets inside a UTF-8 sequence leave bytes
    /// that read as U+FFFD; muiTextBlock_FindDeletion and muiNode_MoveTextPosition give
    /// offsets on grapheme cluster boundaries.
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @param start    The first byte replaced.
    /// @param end      The byte after the last; start for an insertion.
    /// @param text     The text put in its place, UTF-8. May be NULL when
    ///                 length is 0, and may be part of the block's text.
    /// @param length   Its length in bytes.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service, the null
    ///         id, a NULL text with a length, start after end, or end past the
    ///         text; `mui_errorLimit` for a result past MUI_MAX_TEXT_BYTES;
    ///         `mui_errorStale` for a block that is gone; `mui_errorCapacity` when memory runs out,
    ///         which keeps the old text; `mui_errorBusy` while the service is
    ///         busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Replace(muiTextService* service,
                                                         muiTextBlockId blockId, size_t start,
                                                         size_t end, const char* text,
                                                         size_t length);

    enum
    {
        // The most spans a block holds.
        MUI_MAX_TEXT_SPANS = 4096
    };

    // A span of a block's text styled apart from the rest: its bytes from
    // start, and the text properties mask names (MUI_TEXT_PROPERTIES bits)
    // with their values in style, which win over the node's computed text
    // style over those bytes. Spans are what a host's rich-text markup
    // turns into; Maul UI parses none.
    typedef struct muiTextSpan
    {
        size_t start;
        size_t length;
        muiPropertyMask mask;
        muiTextStyle style;
    } muiTextSpan;

    /// Sets the spans of a block's text, copied, replacing the ones it had;
    /// later ones win where they overlap, as a stack of styles does.
    /// Spans set the text color, the decoration and its color, and the
    /// font, size, weight and slant their runs are shaped in, the node's
    /// synthesis kept: a size is
    /// against the node's, as a child's text is against its parent's, and
    /// a line is as tall as the runs on it reach. A block
    /// takes up to 31 run styles apart from the node's; a span making more
    /// is shaped in the style under it. Setting the text drops them; replacing
    /// a range moves those after it, a span growing with text put strictly
    /// inside it; a span start inside the range goes to the new text's
    /// end, a span end inside it to the range's start, and a span left
    /// empty is dropped. Mark the nodes showing the block changed
    /// (muiNode_MarkContentChanged).
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @param spans    The spans; NULL when count is 0.
    /// @param count    How many, at most MUI_MAX_TEXT_SPANS; 0 clears them.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service, the null
    ///         id, NULL spans with a count, a span empty, past the text or
    ///         with an edge inside a UTF-8 sequence, a mask naming another
    ///         property, or a value not valid for its property;
    ///         `mui_errorLimit` for more than MUI_MAX_TEXT_SPANS;
    ///         `mui_errorStale` for a block that is gone; `mui_errorCapacity`
    ///         when memory runs out, which keeps the old spans;
    ///         `mui_errorBusy` while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_SetSpans(muiTextService* service,
                                                          muiTextBlockId blockId,
                                                          const muiTextSpan* spans, uint32_t count);

    /// Reads a block's spans, as moved by the edits since they were set:
    /// what a host saves of a block's rich text.
    ///
    /// @param service    The service.
    /// @param blockId    The block.
    /// @param spansOut   Receives them, valid until its spans or text change or
    ///                   the block is destroyed; NULL for none and on
    ///                   failure.
    /// @param countOut   Receives how many. 0 on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or the
    ///         null id; `mui_errorStale` for a block that is gone.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_GetSpans(const muiTextService* service,
                                                          muiTextBlockId blockId,
                                                          const muiTextSpan** spansOut,
                                                          uint32_t* countOut);

    /// Reads a block's text.
    ///
    /// @param service    The service.
    /// @param blockId    The block.
    /// @param textOut    Receives its bytes, valid until its text is set,
    ///                   replaced or the block destroyed; never NULL but on
    ///                   failure, which gives NULL.
    /// @param lengthOut  Receives its length in bytes. 0 on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or the
    ///         null id; `mui_errorStale` for a block that is gone.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_GetText(const muiTextService* service,
                                                         muiTextBlockId blockId,
                                                         const char** textOut, size_t* lengthOut);

    /// Returns a block's key, for a node's host key: never 0.
    ///
    /// @param blockId  The block.
    /// @return The key.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API uint64_t muiTextBlock_GetKey(muiTextBlockId blockId);

    /// Returns a font's key, for a text style's font: never 0, which names
    /// the service's default font. Text laid out in it draws glyph runs
    /// whose keys name an instance of the font as well: the axes and the
    /// bold or oblique the style's weight, slant and size make of it,
    /// which glyph images and atlases rebuild from the key. A null id's
    /// key is 0.
    ///
    /// @param fontId  The font.
    /// @return The key.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API uint64_t muiFont_GetKey(muiFontId fontId);

    /// Returns a font family's key, for a text style's font: never 0, and
    /// apart from every font's key.
    ///
    /// @param familyId  The family.
    /// @return The key; 0 for the null id.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API uint64_t muiFontFamily_GetKey(muiFontFamilyId familyId);

    /// Sets the font a text style's font key 0 names; the null id sets
    /// none, and text in font 0 then draws nothing.
    ///
    /// @param service  The service.
    /// @param fontId   The font, or the null id.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service;
    ///         `mui_errorStale` for a font that is gone; `mui_errorBusy` while
    ///         the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextService_SetDefaultFont(muiTextService* service,
                                                                  muiFontId fontId);

    /// Sets the fonts tried, in order, for characters a style's font or
    /// family, and its family's fallbacks, lack: each grapheme cluster is
    /// drawn in the first that has all its characters, characters of no
    /// one script staying in the font before them when it has them.
    /// Lines keep the metrics of the style's own font.
    ///
    /// @param service  The service.
    /// @param keys     Keys of fonts and families; may be NULL when count
    ///                 is 0.
    /// @param count    Up to MUI_MAX_FALLBACKS; 0 for none.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service, NULL keys
    ///         with a count or a key that is no font's or family's;
    ///         `mui_errorLimit` for more than MUI_MAX_FALLBACKS;
    ///         `mui_errorStale` for one that is gone. On failure the
    ///         fallbacks stay as they were; `mui_errorBusy` while the service
    ///         is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextService_SetFallbackFonts(muiTextService* service,
                                                                    const uint64_t* keys,
                                                                    uint32_t count);

    /// Counts the times a block could not be laid out for want of memory,
    /// or because a password's bullets would pass MUI_MAX_TEXT_BYTES.
    /// Its measure then answers NaN and its painting calls
    /// muiDrawSink_Fail, so that layout and the next build ask again.
    ///
    /// @param service  The service; NULL gives 0.
    /// @return The count.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_API uint64_t muiTextService_GetLayoutFailureCount(const muiTextService* service);

    /// Measures a text block's lines, as a muiMeasureFunction: user is a
    /// muiTextHost, and hostKey a block's key. The width breaks lines:
    /// exact and at-most sizes wrap them to it, max-content keeps only the
    /// text's own line breaks, min-content breaks at every opportunity. The
    /// height is the lines' heights; an empty block is 0 by 0, and one
    /// being edited (muiTextBlock_SetEditing) a line's height, for its
    /// caret. A key that names no block, a font key that names no font, or
    /// a node whose text does not wrap measure as their lines allow; none
    /// of them is an error.
    ///
    /// @param user     A muiTextHost.
    /// @param nodeId   The node, whose text style is read.
    /// @param hostKey  The block's key.
    /// @param width    The width request.
    /// @param height   The height request, which the text does not use.
    /// @return The content box size; NaN by NaN when memory runs out, or
    ///         when a password's bullets would pass MUI_MAX_TEXT_BYTES,
    ///         which layout measures again (muiMeasureFunction); 0 by 0, with
    ///         one misuse counted, while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service and context are used by one
    /// thread at a time.
    MUI_API muiSize muiMeasureText(void* user, muiNodeId nodeId, uint64_t hostKey,
                                   muiMeasureAxis width, muiMeasureAxis height);

    /// Paints a text block's lines into a draw list, as a
    /// muiPaintFunction: user is a muiTextHost, and hostKey a block's key.
    /// Lines break to the content box's width, are ordered for display and
    /// aligned by the text style, and are drawn as glyph runs.
    ///
    /// @param user     A muiTextHost.
    /// @param nodeId   The node, whose text style is read.
    /// @param hostKey  The block's key.
    /// @param width    The content box's width.
    /// @param height   The content box's height.
    /// @param sink     Where the runs go. Nothing goes there, and one misuse
    ///                 is counted, while the service is busy. When memory
    ///                 runs out the text is told failed (muiDrawSink_Fail).
    /// @par Thread safety
    /// Safe from any thread; the service and context are used by one
    /// thread at a time.
    MUI_API void muiPaintText(void* user, muiNodeId nodeId, uint64_t hostKey, float width,
                              float height, muiDrawSink* sink);

    /// Reads a text block's text for accessibility, as a
    /// maul-ui/access.h's muiAccessTextFunction: user is a muiTextHost,
    /// and hostKey a block's key. The block's text, which the record
    /// leaves out when it is not well-formed UTF-8; for an editing
    /// password (maul-ui/text_editor.h), a bullet per character, as it
    /// is shown. An editing block gives its selection; given shown, its
    /// lines as painting breaks them at the node's content box's width,
    /// with their grapheme clusters for the lines within a shown height
    /// of shown (at most 16,384 clusters, the nearest lines first), and
    /// its words, a password none.
    ///
    /// @param user        A muiTextHost.
    /// @param nodeId      The node.
    /// @param hostKey     The block's key.
    /// @param shown       The part of the node shown, in its own space;
    ///                    NULL to read neither lines nor words.
    /// @param contentOut  Receives the text, its selection, lines, words
    ///                    and clusters, valid until the block is edited
    ///                    or destroyed, or read again; unchanged when the
    ///                    call gives false.
    /// @return Whether the key names a block; false, too, when memory
    ///         for a password's bullets runs out, for a NULL contentOut
    ///         or while the service is busy, which counts one misuse.
    ///         Lines and words are given whole or not at all: when any
    ///         line, or its clusters, cannot be read for want of memory or
    ///         a font, no lines are given, and when any word cannot, no
    ///         words; the text is given still.
    /// @par Thread safety
    /// Safe from any thread; the service and context are used by one
    /// thread at a time.
    MUI_API bool muiReadAccessText(void* user, muiNodeId nodeId, uint64_t hostKey,
                                   const muiRect* shown, muiAccessContent* contentOut);

    /// muiBaselineFunction: user is a muiTextHost, and hostKey a block's
    /// key. Lines are a line height apart from the content box's top, so
    /// the first baseline does not depend on the width.
    ///
    /// @param user     A muiTextHost.
    /// @param nodeId   The node, whose text style is read.
    /// @param hostKey  The block's key.
    /// @param width    The content box's width, which the baseline does not
    ///                 use.
    /// @param height   The content box's height, which it does not use.
    /// @return The baseline's distance down from the content box's top;
    ///         NaN for empty text that is not being edited, which has no
    ///         lines, where muiMeasureText measures nothing, and while the
    ///         service is busy, which counts one misuse; +infinity when
    ///         memory runs out, which layout asks again
    ///         (muiBaselineFunction).
    /// @par Thread safety
    /// Safe from any thread; the service and context are used by one
    /// thread at a time.
    MUI_API float muiMeasureTextBaseline(void* user, muiNodeId nodeId, uint64_t hostKey,
                                         float width, float height);

#ifdef __cplusplus
}
#endif

#endif // MAUL_UI_TEXT_BLOCK_H
