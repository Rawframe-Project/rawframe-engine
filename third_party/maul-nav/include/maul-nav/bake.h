// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The bake's settings and its input surface: the def a bake runs with,
// the agent profile it bakes for, the named limits that bound its work,
// and the triangle meshes a host hands it, each checked before any work.

#ifndef MAUL_NAV_BAKE_H
#define MAUL_NAV_BAKE_H

#include "maul-nav/base.h"

#ifdef __cplusplus
extern "C"
{
#endif

// The number of area types: 0 is unwalkable, 1 to 63 are walkable kinds a
// query filter costs and includes or excludes.
#define MNAV_AREA_TYPES 64

// The range of a cell's size and height, in meters.
#define MNAV_MIN_CELL_SIZE 0.001f
#define MNAV_MAX_CELL_SIZE 10.0f

// The range of a tile's side, in cells.
#define MNAV_MIN_TILE_CELLS 16
#define MNAV_MAX_TILE_CELLS 1024

// The most a simplified wall may stray from the cells it follows, in
// meters: a tile's side at the largest cells and tiles.
#define MNAV_MAX_EDGE_ERROR (MNAV_MAX_CELL_SIZE * MNAV_MAX_TILE_CELLS)

// How far input may lie from the bake's origin: horizontally, in cells of
// the bake's cell size; vertically, in cells of its cell height, up or down.
#define MNAV_MAX_EXTENT_CELLS 4194304
#define MNAV_MAX_HEIGHT_CELLS 32767

// The most corners a piece of an input triangle holds as a bake cuts it
// along cell lines: seven in exact arithmetic, and one more where rounding
// splits a cut. Input whose piece would pass it is refused.
#define MNAV_MAX_PIECE_CORNERS 12

// The most entries a tile index holds: listed triangles or outlines,
// summed over the tiles each reaches, and tiles its grid spans.
#define MNAV_MAX_INDEX_ENTRIES 2147483646

// The largest values the named limits may take.
#define MNAV_MAX_INPUT_TRIANGLES 268435456
#define MNAV_MAX_TILE_SPANS      67108864
#define MNAV_MAX_TILE_POLYGONS   65535
#define MNAV_MAX_TILE_VERTICES   65535
// The most tiles a tile cache may hold.
#define MNAV_MAX_CACHED_TILES 1048576

// The most detail vertices one polygon holds, its own corners included,
// as many as a detail triangle's one-byte corners reach, and the most
// detail samples inside one of its edges: six edges of
// MNAV_MAX_DETAIL_EDGE_SAMPLES samples and their corners, 252, always fit.
#define MNAV_MAX_DETAIL_VERTICES     255
#define MNAV_MAX_DETAIL_EDGE_SAMPLES 41

    // An area type: a number from 0 to MNAV_AREA_TYPES - 1 that the host
    // chooses, which a query filter's costs index. It is a value, not an
    // enumeration; the two constants below name common values.
    typedef uint8_t mnavAreaType;

    enum
    {
        // Not walkable: triangles of this area contribute nothing walkable
        // and block what lies under them.
        mnav_areaNone = 0,
        // The walkable area a triangle has when its mesh gives no areas.
        mnav_areaWalkable = 1,
    };

    // The agent a navmesh is baked for, in meters and degrees (one
    // profile per navmesh).
    typedef struct mnavAgentProfile
    {
        // The agent's radius: walkable area keeps this far from walls. At
        // least 0.
        float radius;
        // The agent's height: walkable area has this much free space above
        // it. More than 0.
        float height;
        // The highest ledge the agent steps up or down. At least 0.
        float stepHeight;
        // The steepest walkable slope, in degrees, from 0 up to but not
        // including 90.
        float maxSlopeDegrees;
    } mnavAgentProfile;

    // The named limits that bound a bake's work. Each is at least 1 and at
    // most its MNAV_MAX_ value. Reaching one is mnav_errorCapacity, never a
    // silent truncation. None is in seconds, so a bake's outcome does not
    // depend on the machine.
    typedef struct mnavBakeLimits
    {
        // Triangles in one bake's input.
        int32_t inputTriangles;
        // Input triangles that touch one tile; its MNAV_MAX_ value is
        // MNAV_MAX_INPUT_TRIANGLES.
        int32_t tileTriangles;
        // Span fragments rasterized into one tile: one per cell a triangle
        // covers, before they merge into spans.
        int32_t tileSpans;
        // Polygons in one tile.
        int32_t tilePolygons;
        // Vertices in one tile.
        int32_t tileVertices;
        // Bytes the bake may hold allocated at once.
        uint64_t memoryBytes;
    } mnavBakeLimits;

    // A clock the host passes in: now returns ticks in a unit of the host's
    // choosing, never going back, and is called from the thread that bakes, in
    // the host's own floating-point environment. It may call nothing of the
    // baker, or of the tile index or tile cache the bake uses: such a call that
    // would change one of them is refused with mnav_errorBusy, one misuse
    // counted.
    typedef struct mnavClock
    {
        uint64_t (*now)(void* context);
        void* context;
    } mnavClock;

    // How a bake runs. Build it with mnavDefaultBakeDef.
    typedef struct mnavBakeDef
    {
        uint32_t cookie;
        // MNAV_ABI_VERSION, set by mnavDefaultBakeDef.
        uint32_t version;
        // The allocator the bake uses; zeroed for the C library's.
        mnavAllocator allocator;
        // The world position the tile grid starts at. Input vertices are
        // relative to it.
        mnavPos3 origin;
        // A cell's side on the ground, in meters, MNAV_MIN_CELL_SIZE to
        // MNAV_MAX_CELL_SIZE.
        float cellSize;
        // A cell's height, in meters, in the same range.
        float cellHeight;
        // A tile's side, in cells, MNAV_MIN_TILE_CELLS to
        // MNAV_MAX_TILE_CELLS.
        int32_t tileCells;
        // The agent the navmesh is for.
        mnavAgentProfile agent;
        // The smallest walkable region kept, in square meters, from 0 to the
        // area of 2^30 cells: smaller islands away from a tile's edge are
        // dropped.
        float minRegionArea;
        // How far a simplified wall may stray from the cells it follows, in
        // meters, 0 to MNAV_MAX_EDGE_ERROR. Walls simplified a cell or more
        // can cross themselves or each other, and a ring that then does not
        // triangulate whole loses the area it did not triangulate; the
        // report counts it in partialRingCount. A region too thin for any
        // wall to stray that far keeps the outline of its cells.
        float maxEdgeError;
        // The longest wall edge, in meters, from 0 to 2^30 cells; 0 for no
        // limit, and a length below a cell limits walls to one cell.
        float maxEdgeLength;
        // How far apart the detail mesh samples the floor's height along
        // polygon edges and inside polygons, in meters, from 0 to 2^26
        // cells; 0 for none, and any other distance below a cell samples
        // every cell. An edge's samples lie on whole sixteenths of a cell
        // along it, and where snapping to them leaves a gap past the
        // distance it takes another sample. It takes at most
        // MNAV_MAX_DETAIL_EDGE_SAMPLES samples inside it, and no more
        // than it has such places, so an edge may still be sampled more
        // widely: a long one, or one whose ends lie a number of cells
        // apart along X and Z that share no factor, which has only 15
        // such places inside it. The report counts every edge with two
        // neighboring samples farther apart than the distance in
        // coarseEdgeCount. maxEdgeLength shortens walls, but not edges
        // between polygons or along a tile's side. A smaller distance, and
        // a detailMaxError near 0, grow the detail data steeply, up to
        // MNAV_MAX_DETAIL_VERTICES vertices a polygon.
        float detailSampleDistance;
        // How far the detail surface may stray from a sampled height, in
        // meters, from 0 to 2^26 cell heights. A polygon whose detail
        // reaches MNAV_MAX_DETAIL_VERTICES keeps the samples that stray
        // most, and the report counts it in cappedDetailCount.
        float detailMaxError;
        // The limits on the work.
        mnavBakeLimits limits;
        // The clock the bake reads between stages for its report; zeroed
        // for none. It never shapes the tile.
        mnavClock clock;
    } mnavBakeDef;

    // The setting a def check refused.
    typedef int32_t mnavBakeSetting;

    enum
    {
        mnav_bakeSettingNone = 0,
        mnav_bakeSettingCookie = 1,
        mnav_bakeSettingAllocator = 2,
        mnav_bakeSettingOrigin = 3,
        mnav_bakeSettingCellSize = 4,
        mnav_bakeSettingCellHeight = 5,
        mnav_bakeSettingTileCells = 6,
        mnav_bakeSettingAgentRadius = 7,
        mnav_bakeSettingAgentHeight = 8,
        mnav_bakeSettingAgentStepHeight = 9,
        mnav_bakeSettingAgentMaxSlope = 10,
        mnav_bakeSettingInputTriangles = 11,
        mnav_bakeSettingTileTriangles = 12,
        mnav_bakeSettingTileSpans = 13,
        mnav_bakeSettingTilePolygons = 14,
        mnav_bakeSettingTileVertices = 15,
        mnav_bakeSettingMemoryBytes = 16,
        mnav_bakeSettingMinRegionArea = 17,
        mnav_bakeSettingMaxEdgeError = 18,
        mnav_bakeSettingMaxEdgeLength = 19,
        mnav_bakeSettingDetailSampleDistance = 20,
        mnav_bakeSettingDetailMaxError = 21,
    };

    // A def check's outcome: the status, and the first setting it refused.
    typedef struct mnavBakeDefResult
    {
        mnavResult result;
        mnavBakeSetting setting;
    } mnavBakeDefResult;

    // What a def's meters become in cells. A quotient within 2^-10 of
    // an integer counts as that integer; heights and the radius then round
    // up and the step height rounds down.
    typedef struct mnavBakeCells
    {
        // The agent's height, in cell heights.
        int32_t agentHeight;
        // The agent's step height, in cell heights.
        int32_t agentStep;
        // The agent's radius, in cells.
        int32_t agentRadius;
        // The border rasterized around each tile beyond its side, in
        // cells: the radius and 3 more.
        int32_t border;
        // The cosine of the maximum slope: a triangle is walkable when its
        // normal's Y is at least this times the normal's length.
        float cosMaxSlope;
        // A tile's side, in meters.
        float tileSize;
        // The minimum region area, in cells.
        int32_t minRegion;
        // The maximum edge error, in cells, unrounded.
        float edgeError;
        // The maximum wall edge length, in cells, rounded down to at least
        // 1; 0 for no limit.
        int32_t edgeLength;
        // The detail sample distance, in sixteenths of a cell, rounded
        // down; 0 for none, at least 16 otherwise.
        int32_t detailSample;
        // The detail maximum error, in sixteenths of a cell height,
        // rounded down.
        int32_t detailError;
    } mnavBakeCells;

    // A triangle mesh in a bake's input.
    typedef struct mnavTriangleMesh
    {
        // The vertices, in meters relative to the bake's origin. Only read
        // during the call.
        const mnavVec3* vertices;
        // The number of vertices, at least 0.
        int32_t vertexCount;
        // Three vertex indices per triangle.
        const int32_t* indices;
        // The number of triangles, at least 0.
        int32_t triangleCount;
        // One area type per triangle, or NULL for mnav_areaWalkable on
        // every triangle.
        const mnavAreaType* areas;
    } mnavTriangleMesh;

// The most samples a terrain may have along either side.
#define MNAV_MAX_TERRAIN_SIDE 65536

    // A terrain: heights sampled on a regular grid, the compact
    // form of the largest input. Each cell between four samples is two
    // triangles split along the diagonal from its lowest X and Z corner.
    typedef struct mnavTerrain
    {
        // The first sample's place, in meters relative to the bake's origin.
        mnavVec3 origin;
        // The distance between samples along X and along Z, in meters,
        // more than 0.
        float spacingX;
        float spacingZ;
        // The samples along X and along Z, 2 to MNAV_MAX_TERRAIN_SIDE.
        int32_t columns;
        int32_t rows;
        // columns times rows heights added to the origin's Y, X fastest.
        // Only read during the call.
        const float* heights;
        // One area type per cell, (columns - 1) times (rows - 1), X
        // fastest, or NULL for mnav_areaWalkable everywhere; a cell of
        // mnav_areaNone is a hole, with no ground at all.
        const mnavAreaType* areas;
    } mnavTerrain;

    // A closed ring of points in a 2D bake's input. The cells whose
    // centers it holds, by the even-odd rule, take its area; one of area
    // mnav_areaNone cuts them out of every other outline.
    typedef struct mnavOutline
    {
        // The points, the last joined back to the first. Only read during
        // the call.
        const mnavVec2* points;
        // The number of points, at least 3.
        int32_t pointCount;
        mnavAreaType area;
    } mnavOutline;

    // What a bake volume does.
    typedef int32_t mnavVolumeKind;

    enum
    {
        // When a bake has include volumes, the ground inside none of them
        // is dropped, before the agent's radius is kept from walls.
        mnav_volumeInclude = 0,
        // The ground inside is dropped before the agent's radius is kept
        // from walls, so agents keep clear of it as of a wall.
        mnav_volumeExclude = 1,
        // The walkable ground inside takes the volume's area after the
        // radius is kept, the last such volume holding it winning.
        mnav_volumeArea = 2,
    };

    // A prism standing on a ring of points: the cells whose centers the
    // ring holds, by the even-odd rule, with their ground from minY to
    // maxY.
    typedef struct mnavBakeVolume
    {
        // The ring, (x, y) being the place (x, 0, y) relative to the bake's
        // origin, the last point joined back to the first. Only read during
        // the call.
        const mnavVec2* points;
        // The number of points, at least 3.
        int32_t pointCount;
        // The heights the ground must lie within, minY at most maxY.
        float minY;
        float maxY;
        mnavVolumeKind kind;
        // For mnav_volumeArea, a walkable area type; otherwise unused.
        mnavAreaType area;
    } mnavBakeVolume;

    // The triangles of a bake's meshes that may reach each tile of a def's
    // grid, so that a bake of one tile reads those alone. Made
    // by mnavCreateTileIndex.
    typedef struct mnavTileIndex mnavTileIndex;

    // Everything a 3D bake reads: triangle meshes, terrains and volumes.
    typedef struct mnavBakeInput
    {
        const mnavTriangleMesh* meshes;
        int32_t meshCount;
        const mnavTerrain* terrains;
        int32_t terrainCount;
        const mnavBakeVolume* volumes;
        int32_t volumeCount;
        // The meshes' tile index, or NULL to read every triangle: made by
        // mnavCreateTileIndex from these meshes, unchanged since, with a
        // def of the same tile grid. Only read during the call.
        const mnavTileIndex* index;
    } mnavBakeInput;

    // Everything a 2D bake reads: outlines.
    typedef struct mnavBake2DInput
    {
        const mnavOutline* outlines;
        int32_t outlineCount;
        // The outlines' tile index, or NULL to read every outline: made by
        // mnavCreateTileIndex2D from these outlines, unchanged since, with
        // a def of the same tile grid. Only read during the call.
        const mnavTileIndex* index;
    } mnavBake2DInput;

    // The kind of input element a check refused.
    typedef int32_t mnavInputElement;

    enum
    {
        // The input as a whole, or no element.
        mnav_elementNone = 0,
        mnav_elementVertex = 1,
        mnav_elementTriangle = 2,
        mnav_elementPoint = 3,
        // A terrain's height sample, and its cell.
        mnav_elementSample = 4,
        mnav_elementCell = 5,
    };

    // The kind of input a check refused.
    typedef int32_t mnavInputKind;

    enum
    {
        // The input as a whole, or none.
        mnav_inputNone = 0,
        mnav_inputMesh = 1,
        mnav_inputTerrain = 2,
        mnav_inputVolume = 3,
        mnav_inputOutline = 4,
        // An obstacle of mnavBaker_RebuildTile.
        mnav_inputObstacle = 5,
    };

    // An input check's outcome: the status, the input it refused, by its
    // kind and its index in that kind's array, and the first element of
    // that input it refused, vertices before triangles, each in ascending
    // index order.
    typedef struct mnavInputResult
    {
        mnavResult result;
        // mnav_inputNone and -1 when no one input is refused: none is, or
        // the arrays, the tile index or the total size are.
        mnavInputKind kind;
        int32_t index;
        // mnav_elementNone and -1 when the input is refused as a whole.
        mnavInputElement element;
        int32_t elementIndex;
    } mnavInputResult;

// The cookie mnavDefaultBakeDef sets and every function that takes a
// bake def checks.
#define MNAV_BAKE_DEF_COOKIE 0x4E415642u

    /// Returns the default bake def: cells of 0.25 m by 0.125 m, tiles of
    /// 128 cells, an agent 0.5 m in radius and 2 m tall that steps 0.75 m
    /// and walks slopes up to 45 degrees, regions of at least 2 square
    /// meters, walls within 0.3 m of the cells and at most 12 m long,
    /// detail samples every 1.5 m within 0.125 m, and limits sized for a
    /// large level.
    /// Built in the program, so that it carries the version of the
    /// headers the program includes.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    static inline mnavBakeDef mnavDefaultBakeDef(void)
    {
#ifdef __cplusplus
        mnavBakeDef def = {};
#else
    mnavBakeDef def = {0};
#endif
        def.cookie = MNAV_BAKE_DEF_COOKIE;
        def.version = MNAV_ABI_VERSION;
        // Powers of two, so the default agent converts to cells exactly.
        def.cellSize = 0.25f;
        def.cellHeight = 0.125f;
        def.tileCells = 128;
        def.agent.radius = 0.5f;
        def.agent.height = 2.0f;
        def.agent.stepHeight = 0.75f;
        def.agent.maxSlopeDegrees = 45.0f;
        def.minRegionArea = 2.0f;
        def.maxEdgeError = 0.3f;
        def.maxEdgeLength = 12.0f;
        def.detailSampleDistance = 1.5f;
        def.detailMaxError = 0.125f;
        def.limits.inputTriangles = 4194304;
        def.limits.tileTriangles = 1048576;
        def.limits.tileSpans = 4194304;
        def.limits.tilePolygons = 8192;
        def.limits.tileVertices = 16384;
        def.limits.memoryBytes = 268435456;
        return def;
    }

    /// Checks a bake def and converts its meters to cells.
    ///
    /// @param def       The def to check.
    /// @param cellsOut  Receives the settings in cells when the def is valid. May
    ///                  be NULL. Left as it was on failure.
    /// @return `mnav_success`; `mnav_errorInvalid` with the setting for a NULL
    /// def, a def without its cookie, an allocator with one function, a NaN, a
    /// value (an infinity included) outside the range its field gives with no
    /// named constant, or an agent radius whose border is wider than a tile;
    /// `mnav_errorLimit` with the setting for a value past an MNAV_MIN_ or
    /// MNAV_MAX_ bound its field names, an infinity and an agent height or step
    /// height past MNAV_MAX_HEIGHT_CELLS included; `mnav_errorVersion` with no
    /// setting for a def built against another version of the headers.
    /// @par Thread safety
    /// Safe from any thread.
    MNAV_NODISCARD MNAV_API mnavBakeDefResult mnavValidateBakeDef(const mnavBakeDef* def,
                                                                  mnavBakeCells* cellsOut);

    /// Checks a 3D bake's whole input as hostile input to a bake with a
    /// def, as mnavBaker_BakeTile checks it, without baking: every mesh,
    /// all of its triangles even with a tile index, every terrain and
    /// volume, their size against the def's inputTriangles limit, and that
    /// the tile index fits them, for an import step that wants to catch bad
    /// input early. Input it accepts, every bake with the def accepts at its
    /// input stage; a bake may still refuse later, for a tile past the
    /// extent, a piece past MNAV_MAX_PIECE_CORNERS or a limit reached, as
    /// mnavBaker_BakeTile's return value says.
    ///
    /// @param def   The bake def the input is for.
    /// @param input The meshes, terrains, volumes and index.
    /// @return `mnav_success`; for a def mnavValidateBakeDef refuses, the
    /// status it gives; `mnav_errorInvalid` for a NULL argument, a negative
    /// count or a NULL array with a positive count, or a tile index that
    /// mnavBaker_BakeTile refuses; for a mesh, a terrain or a volume, the
    /// status mnavBaker_BakeTile gives it, the input and its element named;
    /// `mnav_errorCapacity` for more input triangles in all than the
    /// inputTriangles limit, a terrain's triangles and a volume's points
    /// counted.
    /// @par Thread safety
    /// Safe from any thread. A tile index may be read by any number of
    /// checks and bakes at once.
    MNAV_NODISCARD MNAV_API mnavInputResult mnavValidateBakeInput(const mnavBakeDef* def,
                                                                  const mnavBakeInput* input);

    /// Checks a 2D bake's whole input as hostile input to a bake with a
    /// def, as mnavBaker_BakeTile2D checks it, without baking: every
    /// outline, their points against the def's inputTriangles limit, and
    /// that the tile index fits them. Input it accepts, every 2D bake with
    /// the def accepts at its input stage; a bake may still refuse later,
    /// as mnavBaker_BakeTile2D's return value says.
    ///
    /// @param def   The bake def the input is for.
    /// @param input The outlines and index.
    /// @return `mnav_success`; for a def mnavValidateBakeDef refuses, the
    /// status it gives; `mnav_errorInvalid` for a NULL argument, a negative
    /// count or NULL outlines with a positive count, or a tile index that
    /// mnavBaker_BakeTile2D refuses; for an outline, the status
    /// mnavBaker_BakeTile2D gives it, the outline and its point named:
    /// `mnav_errorInvalid` for fewer than 3 points, an area of
    /// MNAV_AREA_TYPES or more, or a point with a NaN coordinate,
    /// `mnav_errorLimit` for a point past the extent input may have, an
    /// infinity included; `mnav_errorCapacity` for more points in all than
    /// the inputTriangles limit.
    /// @par Thread safety
    /// Safe from any thread. A tile index may be read by any number of
    /// checks and bakes at once.
    MNAV_NODISCARD MNAV_API mnavInputResult mnavValidateBake2DInput(const mnavBakeDef* def,
                                                                    const mnavBake2DInput* input);

// The tile format version this library writes and reads.
#define MNAV_TILE_FORMAT 4

// The navmesh bake's generation, written into every tile and hashed into
// its fingerprint. It rises with any change to the library that gives
// other tile bytes for the same def and input, and only then, so a tile a
// host keeps by its fingerprint goes stale exactly when a bake would
// differ, not at every release.
#define MNAV_BAKE_GENERATOR 7

    // A baker: the def it was made with, its memory, and the last tile it
    // baked. Made by mnavCreateBaker.
    typedef struct mnavBaker mnavBaker;

    // The stage a bake ended in.
    typedef int32_t mnavBakeStage;

    enum
    {
        mnav_stageInput = 0,
        mnav_stageRasterize = 1,
        mnav_stageCompact = 2,
        mnav_stageErode = 3,
        mnav_stageRegions = 4,
        mnav_stageContours = 5,
        mnav_stageHoles = 6,
        mnav_stagePolygons = 7,
        mnav_stageBorderVertices = 8,
        mnav_stageLinks = 9,
        mnav_stageDetail = 10,
        mnav_stageEncode = 11,
        // Every stage ran.
        mnav_stageDone = 12,
    };

// The stages a report times, mnav_stageInput to mnav_stageEncode.
#define MNAV_BAKE_STAGES 12

    // What a bake did: its result and the stage it ended in, the first
    // input refused, what the tile holds, and every piece of work it gave
    // up on rather than fail.
    typedef struct mnavBakeReport
    {
        mnavResult result;
        mnavBakeStage stage;
        // The first input refused, by its kind and index, and what its
        // check found.
        mnavInputResult input;
        // The hash of everything that shaped the tile: the generator's
        // version, the def's settings, the tile's place and the input
        // triangles that reach it, in input order. Written into the tile.
        uint64_t fingerprint;
        // Input triangles that reach the tile, walkable open spans,
        // regions, polygons, vertices, detail vertices and triangles.
        int32_t triangleCount;
        int32_t spanCount;
        int32_t regionCount;
        int32_t polygonCount;
        int32_t vertexCount;
        int32_t detailVertexCount;
        int32_t detailTriangleCount;
        // The tile's bytes, and the most memory the bake held at once.
        uint64_t tileBytes;
        uint64_t memoryPeak;
        // For each stage, by mnavBakeStage: the clock's ticks it took, 0
        // without a clock or for a stage not reached, and the most memory
        // held at once while it ran.
        uint64_t stageTicks[MNAV_BAKE_STAGES];
        uint64_t stageMemory[MNAV_BAKE_STAGES];
        // Holes that no bridge could join to their outline, polygon rings
        // whose triangulation stopped short, detail samples that found no
        // height and took the polygon's, polygons whose detail reached
        // MNAV_MAX_DETAIL_VERTICES with samples still beyond the maximum
        // error, and polygon edges, each counted once, sampled more widely
        // than detailSampleDistance (see there). Rings cut short usually
        // come from a large maxEdgeError.
        int32_t holesDropped;
        int32_t partialRingCount;
        int32_t fallbackHeightCount;
        int32_t cappedDetailCount;
        int32_t coarseEdgeCount;
        // Islands of walkable space smaller than the minimum region area
        // and away from the tile's border, dropped.
        int32_t regionsDropped;
    } mnavBakeReport;

    /// Makes a baker from a def: checks the def and keeps a copy, its
    /// allocator and its memory limit.
    ///
    /// @param def       The def.
    /// @param bakerOut  Receives the baker, or NULL on failure.
    /// @return `mnav_success`; for a def mnavValidateBakeDef refuses, the
    /// status and setting it gives; `mnav_errorInvalid` for a NULL bakerOut;
    /// `mnav_errorCapacity` when the baker does not fit the def's memory
    /// limit or the allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MNAV_NODISCARD MNAV_API mnavBakeDefResult mnavCreateBaker(const mnavBakeDef* def,
                                                              mnavBaker** bakerOut);

    /// Destroys a baker and the tile it holds. Called back in from host code a
    /// call on the baker runs (an allocator, the clock), it does nothing and
    /// counts one misuse.
    ///
    /// @param baker  The baker, or NULL.
    /// @par Thread safety
    /// Safe from any thread; the baker is used by one thread at a time.
    MNAV_API void mnavDestroyBaker(mnavBaker* baker);

    /// Returns how many calls against the baker were refused as misuse since it
    /// was made: an argument refused with `mnav_errorInvalid` when the baker
    /// was the first object the call was given, and a call back in from host
    /// code it ran (`mnav_errorBusy`).
    ///
    /// @param baker The baker.
    /// @return The count; 0 for NULL.
    /// @par Thread safety
    /// Safe from any thread. It may be read at any time, also while host
    /// code the object runs calls back in.
    MNAV_API uint64_t mnavBaker_GetMisuse(const mnavBaker* baker);

    /// Bakes tile (tileX, tileZ) of triangle meshes and terrains, shaped
    /// by volumes: checks the input, then rasterizes, filters,
    /// partitions, traces and triangulates the tile and lays its detail,
    /// and keeps the tile's bytes for mnavBaker_CopyTile, in place of any
    /// tile baked before. The same input and def give the same bytes on
    /// every platform. A terrain's triangles count as input triangles,
    /// after the meshes', toward the limits and the fingerprint, and a
    /// volume's points count as input triangles too. The report names a
    /// refused mesh, terrain or volume by its kind and its index in that
    /// kind's array. Given a tile index, the bake checks each mesh's counts
    /// and pointers and then only the triangles the index lists for the
    /// tile, with their vertices, before reading them.
    ///
    /// @param baker     The baker; the tile it held before is dropped.
    /// @param input     The meshes, terrains, volumes and index, in the
    ///                  def's frame.
    /// @param tileX     The tile's column in the grid from the origin.
    /// @param tileZ     The tile's row.
    /// @param reportOut Receives what the bake did. May be NULL. Written on failure
    ///                  too, naming it.
    /// @return `mnav_success`; `mnav_errorInvalid` for a NULL baker or input, a
    /// negative count, NULL meshes, terrains or volumes with a positive count,
    /// or a mesh mnavValidateBakeInput refuses (the report names it); a
    /// terrain with fewer than 2 samples on a side, a spacing not more than 0 or not finite, a NaN
    /// height (the sample) or an area of MNAV_AREA_TYPES or more (the cell) is
    /// `mnav_errorInvalid`, a side past MNAV_MAX_TERRAIN_SIDE or a sample past
    /// the extent input may have `mnav_errorLimit`; a volume with fewer than 3
    /// points, a negative kind or one past mnav_volumeArea, an area volume's
    /// area not walkable, heights not finite or backward, or a NaN point
    /// coordinate (the point) is
    /// `mnav_errorInvalid`, a point past the extent, an infinity included (the
    /// point), `mnav_errorLimit`; a tile index made for another grid, another
    /// number of meshes or another number of triangles in a mesh is
    /// `mnav_errorInvalid`; `mnav_errorLimit` for a mesh past the extent, a
    /// tile past it, or a triangle that rasterizing cuts into a piece of more
    /// than MNAV_MAX_PIECE_CORNERS corners, which only rounding can cause (the
    /// report's stage says where); `mnav_errorCapacity` when a named limit or
    /// the memory limit is reached or the allocator fails. On failure the baker
    /// holds no tile. Also `mnav_errorBusy` when called back in from host code
    /// a call on the baker runs (an allocator, the clock), one misuse counted.
    /// @par Thread safety
    /// Safe from any thread; the baker is used by one thread at a time.
    /// Bakers share nothing, so one per thread bakes tiles in parallel.
    MNAV_NODISCARD MNAV_API mnavResult mnavBaker_BakeTile(mnavBaker* baker,
                                                          const mnavBakeInput* input, int32_t tileX,
                                                          int32_t tileZ, mnavBakeReport* reportOut);

    /// Makes a tile index of meshes for a def's tile grid:
    /// checks every mesh as a bake does, then lists for each tile the
    /// triangles whose ground bounds, widened by the tile's border and two
    /// cells, reach it, in input order. A bake given the index through
    /// mnavBakeInput reads only the tile's list and makes the same tile,
    /// to the byte, as a bake that reads every triangle. Changing a mesh's
    /// vertices or triangles calls for a new index.
    ///
    /// @param def       The def; the index fits defs with its cell size,
    ///                  tile cells and agent radius.
    /// @param meshes    The meshes, in the def's frame. Only read during
    ///                  the call.
    /// @param meshCount The number of meshes, at least 0.
    /// @param indexOut  Receives the index, or NULL on failure.
    /// @param reportOut Receives the result, the first mesh refused and
    ///                  what its check found, and the memory peak; the
    ///                  other fields are 0. May be NULL. Written on failure
    ///                  too, naming it.
    /// @return `mnav_success`; for a def mnavValidateBakeDef refuses, the
    /// status it gives; for a mesh mnavValidateBakeInput refuses, the
    /// status it gives; `mnav_errorInvalid` for a NULL indexOut, a negative
    /// count or NULL meshes with a positive count; `mnav_errorLimit` past
    /// MNAV_MAX_INDEX_ENTRIES listed triangles or tiles of the grid;
    /// `mnav_errorCapacity` past the def's memory limit or when the allocator
    /// fails.
    /// @par Thread safety
    /// Safe from any thread. An index is never changed after it is made,
    /// so any number of bakes on any threads may read it at once.
    MNAV_NODISCARD MNAV_API mnavResult mnavCreateTileIndex(const mnavBakeDef* def,
                                                           const mnavTriangleMesh* meshes,
                                                           int32_t meshCount,
                                                           mnavTileIndex** indexOut,
                                                           mnavBakeReport* reportOut);

    /// Makes a tile index of 2D outlines for a def's tile grid,
    /// as mnavCreateTileIndex does of meshes: checks every
    /// outline as a 2D bake does, then lists for each tile the outlines
    /// whose bounds, widened by the tile's border and two cells, reach it,
    /// in input order. A bake given the index through mnavBake2DInput reads
    /// only the tile's list and makes the same tile, to the byte.
    ///
    /// @param def          The def; the index fits defs with its cell
    ///                     size, tile cells and agent radius.
    /// @param outlines     The outlines, in the def's frame. Only read
    ///                     during the call.
    /// @param outlineCount The number of outlines, at least 0.
    /// @param indexOut     Receives the index, or NULL on failure.
    /// @param reportOut    Receives the result, the first outline refused
    ///                     and what its check found, and the memory peak;
    ///                     the other fields are 0. May be NULL. Written on
    ///                     failure too, naming it.
    /// @return As mnavCreateTileIndex, for outlines.
    /// @par Thread safety
    /// Safe from any thread. An index is never changed after it is made,
    /// so any number of bakes on any threads may read it at once.
    MNAV_NODISCARD MNAV_API mnavResult mnavCreateTileIndex2D(const mnavBakeDef* def,
                                                             const mnavOutline* outlines,
                                                             int32_t outlineCount,
                                                             mnavTileIndex** indexOut,
                                                             mnavBakeReport* reportOut);

    /// Destroys a tile index. Called back in from the index's allocator, or
    /// from host code a bake reading the index runs, it does nothing and counts
    /// one misuse.
    ///
    /// @param index  The index, or NULL.
    /// @par Thread safety
    /// Safe from any thread; the index is used by one thread at a time.
    /// No bake may be reading it.
    MNAV_API void mnavDestroyTileIndex(mnavTileIndex* index);

    /// Returns how many calls against the tile index were refused as misuse
    /// since it was made: an argument refused with `mnav_errorInvalid` when the
    /// tile index was the first object the call was given, and a call back in
    /// from host code it ran (`mnav_errorBusy`).
    ///
    /// @param index The index.
    /// @return The count; 0 for NULL.
    /// @par Thread safety
    /// Safe from any thread. It may be read at any time, also while host
    /// code the object runs calls back in.
    MNAV_API uint64_t mnavTileIndex_GetMisuse(const mnavTileIndex* index);

    /// Bakes tile (tileX, tileZ) of 2D outlines: checks the outlines,
    /// fills the cells whose centers a walkable outline holds and no
    /// obstruction does as a flat floor at height 0, with the highest
    /// area among the outlines holding them, then erodes, partitions,
    /// traces and triangulates as mnavBaker_BakeTile does; the walkable filters,
    /// which judge heights, do not run. The report names a refused outline,
    /// and its triangles count the outlines reaching the tile.
    /// Given a tile index of the outlines, the bake checks only the
    /// outlines it lists for the tile, which hold every outline reaching
    /// it, and makes the same tile to the byte; the total of the points
    /// still counts every outline.
    ///
    /// @param baker     The baker; the tile it held before is dropped.
    /// @param input     The outlines and the index, in the def's frame.
    /// @param tileX     The tile's column in the grid from the origin.
    /// @param tileZ     The tile's row.
    /// @param reportOut Receives what the bake did. May be NULL. Written on failure
    ///                  too, naming it.
    /// @return As mnavBaker_BakeTile, for outlines: a NULL input is
    /// `mnav_errorInvalid`, and so is a tile index made for another grid, for
    /// meshes, or for another number of outlines or of points in one; also
    /// `mnav_errorCapacity` for more points in all than the inputTriangles
    /// limit, or more outlines reaching the tile than the tileTriangles limit.
    /// Also `mnav_errorBusy` when called back in from host code a call on the
    /// baker runs (an allocator, the clock), one misuse counted.
    /// @par Thread safety
    /// Safe from any thread; the baker is used by one thread at a time.
    /// Bakers share nothing, so one per thread bakes tiles in parallel.
    MNAV_NODISCARD MNAV_API mnavResult mnavBaker_BakeTile2D(mnavBaker* baker,
                                                            const mnavBake2DInput* input,
                                                            int32_t tileX, int32_t tileZ,
                                                            mnavBakeReport* reportOut);

    /// Copies the last baked tile's bytes into caller memory.
    ///
    /// @param baker     The baker.
    /// @param bufferOut Receives the bytes: at least capacity bytes; may be
    ///                  NULL when capacity is 0. Zeroed over the capacity on
    ///                  any failure, a buffer too small included.
    /// @param capacity  The buffer's size in bytes.
    /// @param sizeOut   Receives the tile's size in bytes. May be NULL. Zeroed on
    ///                  any failure but mnav_errorCapacity, which gives the size.
    /// @return `mnav_success`; `mnav_errorCapacity` when the buffer is
    /// smaller than the tile, with the size still written;
    /// `mnav_errorInvalid` for a NULL baker or a NULL buffer with a
    /// positive capacity; `mnav_errorState` for a baker holding no tile,
    /// before its first bake or after a failed one.
    /// @par Thread safety
    /// Safe from any thread; the baker is used by one thread at a time.
    MNAV_NODISCARD MNAV_API mnavResult mnavBaker_CopyTile(const mnavBaker* baker,
                                                          uint8_t* bufferOut, size_t capacity,
                                                          size_t* sizeOut);

    // The limits of a tile cache.
    typedef struct mnavTileCacheLimits
    {
        // Tiles held at once, 1 to MNAV_MAX_CACHED_TILES.
        int32_t tiles;
        // Bytes held at once, at least 1.
        uint64_t memoryBytes;
    } mnavTileCacheLimits;

    // How a tile cache is made. Build it with mnavDefaultTileCacheDef.
    typedef struct mnavTileCacheDef
    {
        uint32_t cookie;
        // MNAV_ABI_VERSION, set by mnavDefaultTileCacheDef.
        uint32_t version;
        // The allocator the cache uses; zeroed for the C library's.
        mnavAllocator allocator;
        mnavTileCacheLimits limits;
    } mnavTileCacheDef;

    // What a baker keeps of baked tiles to rebuild them with obstacles:
    // each tile's open-space field as it stands before
    // volumes apply, compressed, the volumes that reach the tile, and the
    // hash of its triangles. Made by mnavCreateTileCache.
    typedef struct mnavTileCache mnavTileCache;

// The cookie mnavDefaultTileCacheDef sets and mnavCreateTileCache checks.
#define MNAV_TILE_CACHE_DEF_COOKIE 0x4354564Du

    /// Returns the default tile cache def: up to 4096 tiles in 64 MiB.
    /// Built in the program, so that it carries the version of the
    /// headers the program includes.
    ///
    /// @return The def.
    /// @par Thread safety
    /// Safe from any thread.
    static inline mnavTileCacheDef mnavDefaultTileCacheDef(void)
    {
#ifdef __cplusplus
        mnavTileCacheDef def = {};
#else
    mnavTileCacheDef def = {0};
#endif
        def.cookie = MNAV_TILE_CACHE_DEF_COOKIE;
        def.version = MNAV_ABI_VERSION;
        def.limits.tiles = 4096;
        def.limits.memoryBytes = 67108864ull;
        return def;
    }

    /// Makes an empty tile cache.
    ///
    /// @param def       The def, from mnavDefaultTileCacheDef.
    /// @param cacheOut  Receives the cache, or NULL on failure.
    /// @return `mnav_success`; `mnav_errorInvalid` for a NULL argument, a def
    /// not from mnavDefaultTileCacheDef, an allocator with one function or a
    /// limit below 1; `mnav_errorVersion` for one built against another
    /// version of the headers; `mnav_errorLimit` for more tiles than
    /// MNAV_MAX_CACHED_TILES; `mnav_errorCapacity` when the cache does not
    /// fit its memory or the allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MNAV_NODISCARD MNAV_API mnavResult mnavCreateTileCache(const mnavTileCacheDef* def,
                                                           mnavTileCache** cacheOut);

    /// Destroys a tile cache and everything it holds. Called back in from host
    /// code a call on the cache runs (an allocator, the clock), it does nothing
    /// and counts one misuse.
    ///
    /// @param cache The cache, or NULL.
    /// @par Thread safety
    /// Safe from any thread; the cache is used by one thread at a time.
    MNAV_API void mnavDestroyTileCache(mnavTileCache* cache);

    /// Returns how many calls against the tile cache were refused as misuse
    /// since it was made: an argument refused with `mnav_errorInvalid` when the
    /// tile cache was the first object the call was given, and a call back in
    /// from host code it ran (`mnav_errorBusy`).
    ///
    /// @param cache The cache.
    /// @return The count; 0 for NULL.
    /// @par Thread safety
    /// Safe from any thread. It may be read at any time, also while host
    /// code the object runs calls back in.
    MNAV_API uint64_t mnavTileCache_GetMisuse(const mnavTileCache* cache);

    /// Bakes a tile as mnavBaker_BakeTile does and keeps what a rebuild
    /// needs in the cache, replacing what it held for the tile.
    ///
    /// @param baker     The baker.
    /// @param cache     The cache.
    /// @param input     The input, as mnavBaker_BakeTile takes it.
    /// @param tileX     The tile's column.
    /// @param tileZ     The tile's row.
    /// @param reportOut Receives the report. May be NULL. Written on failure too,
    ///                  naming it.
    /// @return As mnavBaker_BakeTile; `mnav_errorInvalid` for a NULL cache;
    /// `mnav_errorCapacity` when the cache holds its most tiles or bytes, with
    /// no tile baked. On any failure but `mnav_errorBusy`, the cache holds
    /// nothing for the tile: its old entry is dropped. Also `mnav_errorBusy`
    /// when called back in from host code a call on the baker or the cache runs
    /// (an allocator, the clock), one misuse counted.
    /// @par Thread safety
    /// Safe from any thread; the baker and the cache are used by one thread
    /// at a time.
    MNAV_NODISCARD MNAV_API mnavResult mnavBaker_BakeTileCached(mnavBaker* baker,
                                                                mnavTileCache* cache,
                                                                const mnavBakeInput* input,
                                                                int32_t tileX, int32_t tileZ,
                                                                mnavBakeReport* reportOut);

    /// Rebuilds a cached tile with obstacles, without its triangles: the
    /// cached field, the cached volumes and then the obstacles, run from
    /// the volumes on. The bytes are those mnavBaker_BakeTile gives the same
    /// input with the obstacles appended to its volumes. An exclude
    /// obstacle carves, an area obstacle changes the area within it.
    ///
    /// @param baker         The baker, made from the def the tile was
    ///                      cached with.
    /// @param cache         The cache.
    /// @param tileX         The tile's column.
    /// @param tileZ         The tile's row.
    /// @param obstacles     The obstacles, as bake volumes. May be NULL
    ///                      when obstacleCount is 0.
    /// @param obstacleCount How many, at least 0.
    /// @param reportOut     Receives the report. May be NULL. Written on failure
    ///                      too, naming it.
    /// @return `mnav_success`; `mnav_errorNotLoaded` for a tile the cache does
    /// not hold; `mnav_errorInvalid` for a NULL argument, a negative count or a
    /// baker of another def; for an obstacle a bake refuses as a volume, the
    /// status the bake gives, the obstacle named in the report; otherwise as
    /// mnavBaker_BakeTile. Also `mnav_errorBusy` when called back in from host code a
    /// call on the baker or the cache runs (an allocator, the clock), one
    /// misuse counted.
    /// @par Thread safety
    /// Safe from any thread; the baker and the cache are used by one thread
    /// at a time.
    MNAV_NODISCARD MNAV_API mnavResult mnavBaker_RebuildTile(mnavBaker* baker, mnavTileCache* cache,
                                                             int32_t tileX, int32_t tileZ,
                                                             const mnavBakeVolume* obstacles,
                                                             int32_t obstacleCount,
                                                             mnavBakeReport* reportOut);

    /// Drops what the cache holds for a tile, if anything. Called back in from
    /// host code a call on the cache runs (an allocator, the clock), it does
    /// nothing and counts one misuse.
    ///
    /// @param cache The cache, or NULL.
    /// @param tileX The tile's column.
    /// @param tileZ The tile's row.
    /// @par Thread safety
    /// Safe from any thread; the cache is used by one thread at a time.
    MNAV_API void mnavTileCache_DropTile(mnavTileCache* cache, int32_t tileX, int32_t tileZ);

    /// Returns the bytes a tile cache holds, its tiles' and its own.
    ///
    /// @param cache The cache.
    /// @return The bytes; 0 for NULL.
    /// @par Thread safety
    /// Safe from any thread; the cache is used by one thread at a time.
    MNAV_API uint64_t mnavTileCache_GetBytes(const mnavTileCache* cache);

#ifdef __cplusplus
}
#endif

#endif // MAUL_NAV_BAKE_H
