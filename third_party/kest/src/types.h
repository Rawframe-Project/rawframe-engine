#ifndef KEST_TYPES_H
#define KEST_TYPES_H

#include "kest.h"
#include "loader.h"

// What a reference is made of, in the one place two layers both read it: the
// low bits are the place in the store and everything above them is the number
// the process handed out. The runtime builds one; the type layer hashes one,
// and hashes the place alone -- the handed-out number is one count shared by
// every machine of a process, so a program that could see it would answer
// differently on the second machine of a run and `deterministic` would be a
// word.
#define KEST_REF_PLACE_BITS 24

typedef enum {
    // Stands in where a type could not be resolved. It compares equal to
    // everything, so one bad annotation reports once instead of at every use.
    KEST_T_ERROR,
    KEST_T_VOID,
    KEST_T_BOOL,
    KEST_T_INT,
    KEST_T_FLOAT,
    KEST_T_TEXT,
    KEST_T_STRUCT,
    KEST_T_ENUM,
    // A set of named bits over an integer of a written width. Not an enum: a
    // value is any combination of the cases, so nothing exhausts it and a
    // `match` does not apply.
    KEST_T_FLAGS,
    KEST_T_ARRAY,
    // `[f32; 16]`: that many, laid out where it stands, and a value like a
    // struct rather than a handle like an array.
    KEST_T_FIXED,
    KEST_T_REF,
    // A slot map that hands out references and can delete what it holds. Not
    // a collector, not a count, not a region: removing marks the slot dead
    // and steps its generation.
    KEST_T_STORE,
    KEST_T_OPTIONAL,
    KEST_T_FN,
    // An imported name. Its members are not resolved yet, so reading one
    // yields an error type without a diagnostic; see the worklog.
    KEST_T_MODULE,
    // A name standing for one type per instance of a generic function. It
    // never reaches the compiler: a call binds it and a copy is compiled with
    // it substituted.
    KEST_T_PARAM,
} KestTypeTag;

typedef struct {
    const char *name;
    KestType *type;
    KestSpan span;
    // Where this member starts inside its struct, in slots. A struct is a
    // value laid out flat, so a nested struct's members are part of the same
    // run and a field is reached by adding offsets rather than by chasing a
    // pointer.
    uint16_t offset;
    // And where it starts in bytes, which is a different number: a slot is
    // eight bytes whatever it holds, and a `f32` is four. The two layouts are
    // for two places: slots on the stack, the host's bytes in memory.
    uint16_t byte_offset;
    // Written `own`, so only the module that declared the shape may name it.
    // Nothing of it reaches the machine: a member is laid out where it was
    // laid out and a host reads what it read.
    bool own;
} KestMember;

// One case of an enum: what it carries, by position, and where each piece
// sits. The tag is slot zero and byte zero, so every case's payload starts
// after it and the tag can be read without knowing which case it is.
typedef struct {
    const char *name;
    KestType **payload;
    uint16_t *offsets;
    uint16_t *byte_offsets;
    uint32_t payload_count;
    // What this one carries, laid out the way anything else is: one piece a
    // slot, at the byte it sits at inside the value. The enum's own layout
    // cannot say it -- which type a payload slot holds depends on the tag -- so
    // it is said here, per case, and `kest_case_of` is the door onto it. Made
    // where the enum's layout is made, because a host asking has nowhere to put
    // one.
    KestPiece *carries;
    uint16_t carry_count;
    KestSpan span;
    // Whether anything in the program wrote this one's name: built it, tested
    // for it, or answered it in a `match`. A set of bits and an enum are the
    // one place where a name inside a shape can go unwritten while the shape
    // itself is held everywhere.
    bool named;
    // `ok`: the case of a `failure` enum that says it worked.
    bool ok;
} KestVariantType;

// Where each name of a list of fields or cases is, by its hash: one more than
// its place in the list, and nought where nothing is. A short list has none
// and is walked.
typedef struct {
    uint32_t *slots;
    uint32_t mask;
} KestNames;

struct KestType {
    KestTypeTag tag;
    // Set for primitives and structs. Composed types are named on demand by
    // kest_type_name, so nothing has to be built for types nobody reports.
    const char *name;
    // ENUM.
    KestVariantType *cases;
    // STRUCT.
    KestMember *members;
    // The names of the one or the other.
    KestNames names;
    // Which file declared it. A primitive has none.
    const KestSource *declared_in;
    // ARRAY, REF, OPTIONAL and FIXED.
    KestType *element;
    // FN.
    KestType **params;
    KestType *result;
    // The name this one function is compiled under, which includes what it
    // takes, because two functions may share a name if they take different
    // things. Set for every function, generic or not.
    const char *symbol;
    // And its type without that name, once something holds it as any of them.
    struct KestType *held;
    // A generic function, whose parameters mention type names. It has no body
    // to compile until a call says what they stand for, so where it was
    // written is kept: a call makes the copy from there.
    const char **type_param_names;
    // And what each of them has to be able to do, one mask a parameter in the
    // same order, out of what the declaration wrote.
    const uint8_t *type_param_wants;
    // And the type each name stands for while the generic's own body is
    // checked, which is a type that can do what the parameter says and
    // nothing else. The signature was resolved against these, so the body has
    // to be checked against the same ones.
    KestType **type_param_stands;
    const KestDecl *decl;
    const KestUnitInfo *unit;
    // A copy of a generic struct: which shape it came from and what it was
    // made with, so a copy inside a generic body can be made again with the
    // names that body was given.
    KestType *shape;
    KestType **type_args;
    // Declared rather than defined here, so the host must provide it and
    // nothing about it can be inferred. The name the host binds is the one
    // written, without the module: which file declared it is Kest's business
    // and not the host's.
    const char *foreign_name;
    // The words are all above and the numbers are all here, which is what
    // keeps a type from being half padding: a `bool` between two pointers is
    // seven bytes of nothing, and this shape had seven of those.
    KestSpan span;
    uint32_t case_count;
    uint32_t member_count;
    // FIXED only: how many.
    uint32_t count;
    uint32_t param_count;
    uint32_t type_param_count;
    uint32_t type_arg_count;
    // Where two of them were found to compare, kept for the reason `writes` is:
    // the program, or for a type with a name in it the first name of the
    // generic it was asked in, since what a name can do is what that one says.
    const void *compares_in;
    // How many slots a value of this type occupies. One for everything that
    // fits in a machine word, and the sum of its members for a struct.
    uint16_t slots;
    // What this type is where memory is shared: the size and alignment a C
    // compiler would give it, so an array of them can be the same bytes the
    // host already has.
    uint16_t byte_size;
    uint16_t byte_align;
    // How many values and cases it is with every one of them written out, set
    // with its size: nought until then, and for what is one word.
    uint32_t spread;
    // Whether the checker found that one is written in a hole: asked wherever
    // a program does it, and answered by a walk of all it holds. Only a yes is
    // kept, since a no says of what.
    bool writes;
    // Whether it was too big or held itself, and so holds nothing now.
    bool refused;
    // What is wrong with it and was said to nobody, where a quiet question had
    // it made. NULL where it was said as it was made.
    struct KestUnsaid *unsaid;
    // INT and FLOAT.
    uint8_t width;
    // PARAM only: what the generic this one stands in for says it can do,
    // which is what the body is checked against.
    uint8_t wants;
    // And what the body actually asked of it, so a generic saying it needs
    // something it never uses is told: a requirement nothing uses refuses
    // types that would have worked, and it is the way a written contract
    // drifts away from the body it is about.
    uint8_t took;
    bool is_signed;
    // Set while the size is being worked out, so a struct that contains
    // itself is caught rather than followed forever.
    bool sizing;
    // How many values it is one inside another, itself among them, set with
    // its size: nought until then, and for what is one word.
    uint8_t deep;
    // Whether anything in the program wrote its name: a field, a parameter,
    // a binding, a value built out of it. A type nothing names is compiled,
    // laid out, and never reachable -- see the warning `check` gives for it.
    bool named;
    bool no_alloc;
    // And that it calls nothing the host provides, which is the other promise
    // and is proved the same way.
    bool no_host;
    bool deterministic;
    bool is_foreign;
    // FN only: a `block(...)`, which a function takes and runs where it was
    // written rather than a value anybody holds.
    bool block;
    // STRUCT only: one of the language's own `vec2`, `vec3` and `vec4`, which
    // have operators a struct a program declares has not.
    bool vector;
    // FN only: `-> bool fails`. Not a part of what the function is as a value
    // -- two types apart only in this are one type -- because it says how a
    // call's answer is read and not what the call does.
    bool fails;
    // ENUM only: `enum E failure`, and every copy of a shape marked so.
    bool failure;
    // How deep this type is, counted the first time it is asked and kept:
    // nought until then. See `kest_type_depth`.
    uint8_t depth;
    // How many types it is written with, counted the first time it is asked
    // and kept: nought until then. See `kest_type_size`.
    uint16_t size;
};

// How deep the types a generic is copied for may be, a type one deep and
// each type it is made of one more: `[[i32]]` is three. A generic that calls
// itself with a bigger type than it was given, or a struct that holds a copy
// of itself over a bigger type, asks for copies without end, and this is
// where that stops (`K0375`).
#define KEST_MOST_TYPE_DEPTH 32

// How many types the types a generic is copied for may be written with, each
// mention counted: `P<[i32], [i32]>` is five. Depth alone does not bound it:
// a struct that holds a copy of itself over a pair of what it was given
// doubles it at every step within the depth, and the name of the copy, which
// is what a copy is found by, with it (`K0377`).
#define KEST_MOST_TYPE_SIZE 4096

// How many values and cases the types of a program may be together, each type
// counted with every case of every enum in it written out: what laying them
// out writes, forty bytes a value and eight a case.
#define KEST_MOST_SPREAD 1048576u

// How many copies of generics a program may make, functions and structs
// together. Depth alone does not end a generic that asks for two bigger
// copies of itself, `f([x])` and `f(o)` with `o: T?` inside `f<T>`: that is
// two to the thirty-second copies, each within the depth (`K0376`). It is five
// times what the largest program the compile benchmark writes makes, and low
// enough that reaching it is quick in every build, the sanitised one too,
// whose arena checks itself at every allocation.
#define KEST_MOST_COPIES 16384u

// How many copies of itself a generic function may ask for from within its own
// copies, however many functions are between (`K0378`). The count of copies
// alone ends one that asks for two bigger copies of itself, but each of the
// 16384 is checked before that, up to most of a second at every key in an
// editor. No program there is asks for one.
#define KEST_MOST_AGAIN 256u

// How many copies up the search for one of the same function goes, so that a
// long chain of functions costs each copy no more than that.
#define KEST_MOST_ASKERS 256u

// What a value was found to be when it was asked without a word said: which
// one, among which names, and with what wanted of it, which is NULL for
// nothing.
typedef struct {
    const KestExpr *asked;
    const KestType *wanted;
    KestType *type;
    uint32_t among;
} KestAnswer;

// Which of the ceilings on types has been said to be reached, each of which is
// said once rather than at every call past it: one copy too many, and one over
// a type too deep or written with too many. What was said while a question was
// quiet was said to nobody, so whoever asks quietly puts back what stood here.
typedef enum {
    KEST_PAST_NONE,
    KEST_PAST_COPIES,
    KEST_PAST_AGAIN,
    KEST_PAST_DEPTH,
    KEST_PAST_SIZE,
    // And on what the types of the program are together: the ones after the
    // first that is refused are over it for what is left, which says nothing
    // about them.
    KEST_PAST_SPREAD,
    // And on how deep values stand one inside another.
    KEST_PAST_DEEP,
    KEST_CEILING_COUNT
} KestCeiling;

typedef struct {
    bool past[KEST_CEILING_COUNT];
} KestCeilings;

// What is wrong with a type that a quiet question had made, kept to be said
// where it is asked for out loud. A type is made once, so it is the same
// whoever asks and in whatever order.
typedef struct KestUnsaid {
    struct KestHeldWord *words;
    // And the types it was made of, which have their own to say. Never the ones
    // that are made of it.
    struct KestHeldType *holds;
    bool said;
    // The ceilings that one of its words is about.
    KestCeilings past;
    // The next that is about to be said.
    struct KestUnsaid *then;
} KestUnsaid;

typedef struct KestHeldWord {
    KestDiag word;
    struct KestHeldWord *next;
} KestHeldWord;

typedef struct KestHeldType {
    KestUnsaid *of;
    struct KestHeldType *next;
} KestHeldType;

// A set of names in scope, as the one it was made from and the name that was
// added. A body read twice adds the same names to the same sets, and is among
// the same ones both times.
typedef struct {
    const KestSource *source;
    const KestType *type;
    uint32_t from;
    uint32_t offset;
    uint32_t among;
} KestScope;

typedef struct KestInstance KestInstance;

typedef struct {
    const char *name;
    KestType *type;
    KestSpan span;
    // Which file declared it, so what is said about it can be shown there.
    const KestSource *source;
    // What was written, for the things the type does not carry: a parameter
    // has a name where it is declared and only a type after that. NULL for a
    // constant, which is a name for a value and has no parameters.
    const KestDecl *decl;
    bool is_const;
    // Whether anything in the program named it: a call, or the name handed
    // around as a value. What this is for is a library, where a function
    // nothing names is one nothing has ever run -- a reader can only count
    // mentions, and a mention in a comment is not one.
    bool named;
    // What a constant is written as, for working it out. A constant is a name
    // for a value and the value is in the tree; nothing else needs this.
    const KestExpr *value;
    // And what it came to, worked out once where it is declared rather than
    // again at every use: a constant read five times was folded five times,
    // and one read no times was never worked out at all -- so a program could
    // carry one that divides by nought and nothing said so. NULL until the
    // compiler has been over it.
    KestValue *folded;
    uint32_t folded_slots;
    // Whether working it out was refused, so that the uses under it say
    // nothing: what a refusal says about a declaration is said once.
    bool would_not_fold;
} KestSymbol;

// Everything one file declares, after names have been resolved to types.
// One place a name was written, and what it turned out to name. The checker
// resolves every name once and threw the answer away; an editor asking "what
// is this" and "where else is it" has to have the same answer the compiler
// had, and working it out again in a second reader is the second semantic
// pipeline this project does not have. So the answers are kept.
typedef struct {
    // The file the name is written in, and where in it.
    const KestSource *source;
    KestSpan span;
    // Where what it names is declared, which is what "go to definition" is.
    // `declared_in` is NULL for a name whose declaration has no file -- a
    // builtin, or a type the language provides.
    const KestSource *declared_in;
    KestSpan declared;
    // What it is, written the way a message writes one. Kept as the type
    // rather than as text, because text of a type costs an allocation and
    // most of these are never asked about.
    const KestType *type;
    // Whether what it names is a name in one body. A local and a global with
    // one spelling are two things, and renaming one must not touch the other.
    bool is_local;
} KestUse;

typedef struct {
    KestArena *arena;
    // How many times this compiler has worked a value out where it was
    // written. A constant is folded once, at its declaration, and every use of
    // it reads what came of that -- so this is one per constant and not one per
    // use, which is the difference a reader can see rather than infer.
    uint32_t folds;
    // And how many times it was asked and there was nothing to work out: a
    // field of a local, a name that is not a constant. The compiler asks the
    // folder of anything that might be one, because that is how it finds out --
    // ninety-one askings to nineteen answers in one example -- so what a fold
    // that comes to nothing costs is what this number is worth reading for.
    uint32_t asked_for_nothing;
    // Whether the last fold stopped because the language does not work that
    // kind of thing out, as against because what was written cannot be worked
    // out. Kept here because a fold is a walk and the answer is about the walk
    // rather than about any one step of it.
    bool fold_never;
    // While a walk written out once a turn is being compiled, what a name the
    // body declared is worth: true for a name the body has, with the value
    // where it holds one and NULL where it does not. NULL otherwise, and then
    // no name of a body is worth anything. Asked only of those the checker says
    // are a body's: what a constant is made of are other constants.
    bool (*held_name)(void *context, const char *name, uint32_t length,
                      const KestValue **value, uint32_t *slots);
    void *held_context;
    // The file being worked on, and the name its declarations live under.
    // Every name is registered under the whole of what the file calls itself,
    // `a.math.twice`, because two modules may share a last part and cannot
    // share the whole; inside its own module the prefix may be left off, and
    // `alias` is the last part a reader writes in front of a name from
    // somewhere else.
    const KestSource *source;
    const char *alias;
    const char *module;
    const KestUnitInfo *unit;
    KestDiags *diags;

    // Primitives and structs, in declaration order.
    KestType **types;
    uint32_t type_count;
    // How many of them there were when the first body was checked, and nought
    // before: every one after those is a copy of a generic.
    uint32_t declared_types;
    uint32_t type_capacity;
    // And where each of them is, by name, for the reason the globals below
    // have one. A program holds every file's types rather than one file's, so
    // the walk that found a type by name was the program's own size for every
    // type any body names: a thousand modules of three functions each spent
    // 45 per cent of a clean check inside it. Slots hold one more than the
    // place they name, so nought is an empty slot.
    uint32_t *types_by_name;
    uint32_t types_by_name_slots;

    // And the ones nothing declared: `[text]`, `Item?`, `ref<Npc>`. A composed
    // type is what it is made of and nothing else, so two written in two
    // places are one type rather than two that answer the same -- which is
    // what the layout table found out the long way round, by holding a
    // hundred and fifty-seven layouts of a type it had already laid out. Kept
    // apart from `types` because those have names and are found by them, and
    // these have none.
    KestType **composed;
    uint32_t composed_count;
    uint32_t composed_capacity;
    // And where each of them is, by what it is made of. One already made of
    // the same thing is the same type, and the walk that found it was the
    // list of every composed type in the program for every `[Thing]` any body
    // writes: at a million lines that was a twelfth of a clean check. Slots
    // hold one more than the place they name.
    uint32_t *composed_by_shape;
    uint32_t composed_by_shape_slots;

    KestSymbol *globals;
    uint32_t global_count;
    uint32_t global_capacity;
    // Where each of them is, by name. Unlike the types above, there are enough
    // of these for the difference to show: the list is walked by name for
    // every declaration and every use, so what it cost was the program's own
    // size squared. Slots hold one more than the place they name, so nought is
    // an empty slot.
    uint32_t *by_name;
    uint32_t by_name_slots;
    // And where each of them was written, which is how everything that walks
    // declarations finds the symbol the checker made for one. That walk was
    // the list again for every declaration -- the contract prover alone spent
    // a twentieth of a clean check in it at a thousand modules. Keyed on the
    // file and the offset, because a span is unique in a file and a file is
    // unique in a program. Slots hold one more than the place they name.
    uint32_t *by_place;
    uint32_t by_place_slots;
    // And the files of this program by the alias a name is written through.
    // Asking whether `alias.name` is a name some module has and this file did
    // not import walked every file, for every dotted name in every body: a
    // project of eighteen hundred modules spent a quarter of a clean check
    // there. Two files may share an alias, so a run of slots holds all of
    // them and a lookup walks the run. Slots hold one more than the file they
    // name.
    uint32_t *files_by_alias;
    uint32_t files_by_alias_slots;

    // What the type names in scope stand for right now. Only a generic
    // signature or a generic body is resolved with any of these set. As many
    // as a declaration wrote: this was a run of eight, and the ninth was
    // dropped without a word, so a shape's own type name was unknown between
    // its own angle brackets.
    const char **bound_names;
    KestType **bound_types;
    uint32_t bound_count;
    uint32_t bound_capacity;
    // Set while what a function takes is resolved, which is the one place a
    // `block(...)` may be written.
    bool block_here;

    // One per set of types a generic function is called with. The checker
    // fills this and the compiler walks it, so a copy exists exactly where it
    // is used and nowhere else.
    KestInstance *instances;
    uint32_t instance_count;
    uint32_t instance_capacity;
    // And where each copy is, by the declaration it is of and the types it
    // was given. The walk that found one compared every copy in the program
    // against the types in hand, and comparing two types is a walk of its
    // own: at a million lines, with one copy of a generic per module, that
    // was a seventh of a clean check. What a slot holds is one more than the
    // copy it names, and what lands on one slot is compared the way it always
    // was.
    uint32_t *instances_by_use;
    uint32_t instances_by_use_slots;
    // Copies of generic structs and enums made so far, which with
    // `instance_count` is what `KEST_MOST_COPIES` holds.
    uint32_t struct_copies;
    // How many sets of names in scope there have been, and each with a name
    // of its own in it. Tables with room for twice what they hold, whose empty
    // places hold no set and nothing asked.
    uint32_t scopes;
    KestScope *scoped;
    uint32_t scope_count;
    uint32_t scope_room;
    // What has been asked quietly.
    KestAnswer *answers;
    uint32_t answer_count;
    uint32_t answer_room;
    // Set when a copy was refused for being one too many.
    bool copies_full;
    // Set where the last copy asked for was refused for being one too many of
    // its own function from within that function's copies.
    bool again_full;
    KestCeilings said;
    // Where every name was written and what it named. Filled by the checker,
    // read by whatever asks about a place in a file.
    KestUse *uses;
    uint32_t use_count;
    uint32_t use_capacity;
    // Each of them once: what was written where, and what it named. A body
    // or a signature can be read more than once on the way to a program -- a
    // generic once and again for every copy, a constant's type where it is
    // declared and where it is checked -- and a use listed twice is a
    // reference shown twice and a rename that sends two edits to one place.
    // What a slot holds is one more than the use it names.
    uint32_t *use_slots;
    uint32_t use_slot_room;
    // Whether a use was left out for want of room. An index short of a use
    // answers a reference list without it and a rename that edits the others,
    // and the program that rename leaves does not compile; so what asks it
    // for every use of a name is told it cannot have them.
    bool uses_short;
    // Whether to keep them at all. A compile run out of a build does not want
    // an index of every name in the program and should not pay for one: the
    // library's is a third again of what a finished build holds. An editor
    // asks for it and everybody else does not.
    bool index_names;
    // Constants that a `[T; N]` counted with. A type is resolved before the
    // constants are declared -- a struct's fields are what a constant of that
    // struct is measured from -- so there is no symbol to mark when a count
    // reads one, and the name is kept until there is.
    // Every file this program is made of. A count is resolved before the
    // constants are symbols, so a `[T; box.CELLS]` is answered by finding the
    // file `box` is and reading what it declares -- which is what this is for
    // and the only thing it is used for.
    const KestUnits *files;
    // The constants each of those files declares, found once a file: a body
    // being folded asks whether every name in it is one, and walking a file of
    // seven thousand functions for each was half of compiling it. NULL until
    // a file is first asked about.
    const KestDecl ***file_constants;
    uint32_t *file_constant_counts;
    KestNames *file_constant_names;
    const char **counted;
    uint32_t counted_count;
    uint32_t counted_capacity;
    // Where each of those is, made when it is first asked for, once there are
    // no more to come.
    KestNames counted_names;
    bool counted_named;
    // Every type this program made, counted where they are made. What is in
    // `types` is the ones with names; a program makes one for every signature,
    // every optional, every run of something, and those are most of them. A
    // tree was countable because the parser makes nodes in three places, and
    // this is the same for the stage above it.
    uint32_t types_made;
    // And what those of them that hold others are together, written out.
    uint64_t spread;
    // While the fields and cases of the program are read, and how many copies
    // of shapes are having theirs filled in; and the types made meanwhile,
    // which have no size until neither is going on.
    bool reading;
    bool filling;
    // How many types are being given a size, each for the one before it.
    uint32_t sizing;
    KestType **unsettled;
    uint32_t unsettled_count;
    uint32_t unsettled_capacity;
    // Whether anything was found wrong with a type and said to nobody.
    bool unsaid;
    // Whether anything in it opens a block of working memory.
    bool scratches;
} KestProgram;

// A generic function with its type names bound. The symbol is what the copy
// is compiled under, which is the name with what it was given written into it.
struct KestInstance {
    const KestDecl *decl;
    const KestUnitInfo *unit;
    const char *symbol;
    KestType *type;
    const char **names;
    KestType **bindings;
    uint32_t count;
    bool checked;
    // Whether that went over the whole body: see `whole` of a function.
    bool whole;
    // Whether something was wrong with what it takes and gives while nothing
    // was said, as `unsaid` of a type.
    bool unsaid;
    // The call that made this copy, and the file it is in. A mistake in a
    // generic body is a mistake in one of its copies, and which one is the
    // call that asked for it.
    KestSpan site;
    const KestSource *site_source;
    // The copy whose body asked for this one, counted from one, and nought for
    // one that no copy asked for.
    uint32_t asker;
    // The first copy of this function that this one comes from, counted from
    // one: itself where none did. And of that first one, how many come from it.
    uint32_t first;
    uint32_t again;
};

// Resolves declarations, their field types and their signatures, reporting
// what it cannot resolve. Returns false only when the host is out of memory.
// What a division leaves over, for a float: the same answer C's `fmod` gives,
// worked out out of arithmetic because the engine is held to libc and nothing
// beyond it. The folder here and the machine ask the one function, which is
// what makes the folded answer and the run one the same by construction rather
// than by two people writing the same twenty lines.
// What the checker still holds when a build is done.
void kest_program_holds(const KestProgram *program, uint32_t *types,
                        uint32_t *globals, uint32_t *found_by,
                        uint32_t *composed);

double kest_left_over(double left, double right);

// `index_names` keeps the answers the checker works out for every name, which
// is what an editor reads and what nothing else does.
KEST_MUST_READ bool kest_check(KestArena *arena, KestDiags *diags,
                               const KestUnits *units, bool index_names,
                               KestProgram **out);

// Points the program at one file, so what follows resolves names the way that
// file writes them.
void kest_program_in(KestProgram *program, const KestUnitInfo *unit);

// Writes down that a name was written here and what it named. Quietly does
// nothing when there is no room, because an index for an editor is not worth
// refusing a compile over.
void kest_program_used(KestProgram *program, const KestSource *source,
                       KestSpan span, const KestSource *declared_in,
                       KestSpan declared, const KestType *type, bool is_local);

// And a type named where it is written, at the last word of what was written
// (`Point` in `thing.Point`), which is the word under a cursor and the one a
// rename changes. A type the language has rather than a file is not kept: it
// has nowhere to send an editor.
void kest_program_type_used(KestProgram *program, KestSpan written,
                            const KestType *type);

// Every name written in this program, in the order they were read. What an
// editor asks of it: which use is under this offset, which declaration it
// points at, and which other uses point at the same one.
const KestUse *kest_program_uses(const KestProgram *program, uint32_t *count);

// Lookup as a file writes it: its own names bare, everything else prefixed
// with the module it came from.
KestType *kest_lookup_type(KestProgram *program, const char *name,
                           size_t length);
KestSymbol *kest_lookup_global(KestProgram *program, const char *name,
                               size_t length);

// Every function declared under this name, in declaration order. A name with
// one meaning has one; a name with several has several, and which is meant is
// settled by what is passed. They are written into `held` when `room` holds
// them all and into the program's arena when it does not, and `count` says how
// many; NULL, with a count of 0, is the arena with no room for them.
KEST_MUST_READ KestSymbol **kest_overloads(KestProgram *program,
                                           const char *name, size_t length,
                                           KestSymbol **held, uint32_t room,
                                           uint32_t *count);

// The one declared at this place. Two functions may share a name, so where a
// declaration is is the only thing that names exactly one of them.
KestSymbol *kest_symbol_at(KestProgram *program, const KestSource *source,
                           KestSpan span);

// Whether this name was reached across a module boundary the file did not ask
// to cross. A name found in the file's own module crosses nothing, and so
// does a host receiver, which is a name with a dot in it and not a module.
bool kest_needs_import(KestProgram *program, const char *name, size_t length);
// Whether this program holds a name written this way under a module this file
// has not imported.
bool kest_out_of_reach(KestProgram *program, const char *name, size_t length);

// What a name hashes to, for the tables that find one. Here rather than in
// each of them because one hash written twice is two the day either moves:
// the program's own indexes and the contract graph's both find a function by
// the name the checker gave it.
uint32_t kest_name_hash(const char *name, size_t length);
// The way a file writes a registered name: the last part of its module and
// then the name.
KEST_MUST_READ const char *kest_written_as(KestProgram *program,
                                           const char *whole);

// And which import a name was reached through, marked where the reach is
// decided rather than where it is offered: the suggestion machine asks whether
// every name in the program needs an import, and a name offered is not a name
// written.
void kest_import_reached(KestProgram *program, const char *name, size_t length);

// The same mark, for a walk that has the alias on its own rather than inside a
// dotted name: `io.pr1nt` reaches `io` and finds nothing under it, which is a
// file that writes the import and would otherwise be told to take it out.
void kest_import_reached_by(KestProgram *program, const char *alias,
                            size_t length);

// Whether this file may write the alias in front of a name. Two things put one
// in reach and they are asked about together, because a walk that asks about
// only one of them disagrees with the others: an import the file wrote, and the
// module the file itself is. What it answers is about the file rather than
// about the program -- a module may be read because another file asked for it,
// and this one still cannot write its name. `kest_needs_import` is the same
// question turned round, and asks this.
bool kest_file_reaches(KestProgram *program, const char *alias, size_t length);

// A module is not a thing in the program: it is what the names under it have in
// common. These three ask about that, and they live here rather than beside one
// walk because both walks ask them -- a module written where a value goes and a
// module written where a type goes are one mistake said twice.
//
// Whether a registered name is one of the names under this module.
bool kest_under_module(const char *whole, const char *name, size_t length);
// Which module a file means by a word it writes in front of a name, or NULL
// for a word this file may not write.
const char *kest_module_for(KestProgram *program, const char *alias,
                            size_t length);

// Whether this file can reach a module of this name, which is so when
// something reachable is declared under it.
bool kest_module_named(KestProgram *program, const char *name, size_t length);

// What a generic's own type name stands for while a signature or a copy's body
// is being resolved, and NULL for a name that is not one of them. Asked where a
// type is written and where a value is: a name that stands for a type is not an
// unknown name wherever it is written.
KestType *kest_bound_type(KestProgram *program, const char *name,
                          size_t length);

// One of the names under it, preferring a name with nothing further after the
// module, and NULL when the file reaches no such module. What it is for is
// being said out loud and being pointed at: the file it was declared in is the
// answer to which `io` a program was read with.
const KestSymbol *kest_first_under(KestProgram *program, const char *name,
                                   size_t length);

// One copy of a generic struct per set of types, made the first time that set
// is written and found again after that.
KEST_MUST_READ KestType *kest_struct_of(KestProgram *program, KestType *shape,
                                        KestType **args, uint32_t count);

// How deep `type` is: one, and one more than the deepest type it is made of --
// what it holds, what it takes and gives, and what it is a copy over -- and
// never more than one past `KEST_MOST_TYPES`. A struct's fields are not what it
// is made of here, because a field may name the struct again. What holds
// another is given its depth as it is made, so nothing walks far for it.
uint32_t kest_type_depth(KestType *type);

// How many types `type` is written with: one, and every mention of each type
// it is made of, counted the way `kest_type_depth` walks and never more than
// one past `KEST_MOST_TYPE_SIZE`.
uint32_t kest_type_size(KestType *type);

// Whether `type` is an error or is made of one, read down what
// `kest_type_depth` reads. An error type agrees with every type, so a copy
// asked for over one would be found as whichever copy its slot reached first:
// a copy is never made or found over one. Bounded by the depth, so it is asked
// after the depth is.
bool kest_type_mentions_error(const KestType *type);

// Whether a type mentions a name that is standing for itself.
bool kest_mentions_name(const KestType *type);

// The same type with every type name replaced by what it stands for. A
// `[T; N]` that comes out bigger than a value may be is refused with K0327 at
// `where`, the call that asked for it, and is a type that is wrong.
KEST_MUST_READ KestType *kest_substitute(KestProgram *program, KestType *type,
                                         const char **names,
                                         KestType **bindings, uint32_t count,
                                         const KestSource *where,
                                         KestSpan span);

// Works out what each type name has to stand for by putting a declared type
// beside the one that was passed. False when two uses disagree. A function
// named where a value goes stands for its type and not for itself: a name
// bound to it would be that one function everywhere the copy says the name.
bool kest_unify(KestProgram *program, const KestType *declared,
                const KestType *given, const char **names, KestType **bindings,
                uint32_t count);

// Binds the type names a generic declaration or instance brought into scope.
// Anything resolved while they are bound sees them and nothing else does.
// Whether a type name may be asked to do this, and a note that the body did
// ask. What is read is what is bound where the question is asked rather than
// what is on the type: two generics in one module share a copy of a shape, and
// the name inside it belongs to whichever of them asked for it first. One door
// rather than a question and a mark beside it, because a question asked
// without the mark is a requirement that reads as one nothing uses.
bool kest_wants(KestProgram *program, const KestType *type, KestCapability bit);
void kest_bind_types(KestProgram *program, const char **names, KestType **types,
                     uint32_t count);
void kest_unbind_types(KestProgram *program);

// The copy of a generic function for one set of types, made if it is the
// first time that set was asked for. `asker` is the copy whose body asks,
// counted from one, or nought.
KEST_MUST_READ KestInstance *
kest_instance_of(KestProgram *program, const KestDecl *decl,
                 const KestUnitInfo *unit, const char **names,
                 KestType **bindings, uint32_t count, uint32_t asker);

KEST_MUST_READ KestType *kest_resolve_type_ref(KestProgram *program,
                                               const KestTypeRef *ref);

// Makes the type of an array holding this element, for a literal whose type
// nobody wrote down.
// Says what was wrong with a type, or one it is made of, that a quiet question
// asked for first.
void kest_say_unsaid(KestProgram *program, KestType *type);

// Whether every type of the program stands after what it holds, those with a
// name and the runs and optionals of them, so that none holds itself and a walk
// of one ends. One that does not is said
// to be a fault of the compiler, and is refused, and then holds nothing.
KEST_MUST_READ bool kest_types_stand(KestProgram *program);

// In a build that checks itself, that every type has the size of what it
// holds.
void kest_types_hold_together(const KestProgram *program);

// The type a value is held as. A declaration's type carries the symbol the
// function was compiled under, which is which function it is, and whether it
// `fails`. A place that may hold another later, and a value that is one of
// several, may be any that fits, so their type has neither. `NULL` where there
// is no room.
KEST_MUST_READ KestType *kest_held_as(KestProgram *program, KestType *given);

// The type of a value that is one of either: `a` where `b` fits it, and
// otherwise, where they differ only in what functions promise, the one that
// promises what both do. It is asked wherever `kest_type_equal` lets a value
// fit a type that promises less, so not of what an array, a store or a
// reference holds, which has to be the same. What does not fit it is no mistake
// of this, and is said where the two are held to it. Made in `arena`; `NULL`
// where there is no room.
KEST_MUST_READ KestType *kest_either_of(KestArena *arena, KestType *a,
                                        KestType *b);

// Something that holds another. One made of more than `KEST_MOST_TYPES`, or too
// big for a value, is refused at `where` and is a type that is wrong.
KEST_MUST_READ KestType *kest_array_of(KestProgram *program, KestType *element,
                                       const KestSource *where, KestSpan span);
// What has no type because something was wrong with it. It is one word, so what
// holds one has a size like any other.
KestType *kest_error_type(KestProgram *program);
KEST_MUST_READ KestType *kest_optional_of(KestProgram *program,
                                          KestType *element,
                                          const KestSource *where,
                                          KestSpan span);
KEST_MUST_READ KestType *kest_ref_of(KestProgram *program, KestType *element,
                                     const KestSource *where, KestSpan span);
// That many of something, laid out where it stands rather than behind a
// handle. Copying one copies all of it. One bigger than a value may be is
// refused with K0327 at `where`, and is a type that is wrong.
KEST_MUST_READ KestType *kest_fixed_of(KestProgram *program, KestType *element,
                                       uint32_t count, const KestSource *where,
                                       KestSpan span);

KestType *kest_find_type(KestProgram *program, const char *name, size_t length);
KestSymbol *kest_find_global(KestProgram *program, const char *name,
                             size_t length);

// The name a program writes for a type, which is the last piece of the one it
// is registered under: a type declared in `examples.flags` is `State` there.
// One place, because a lend matches on it and a message prints it.
const char *kest_type_written(const KestType *type);

// The closest declared name, or NULL when nothing is close enough to be worth
// putting in front of a reader. A wrong suggestion costs more than none.
const char *kest_nearest_global(KestProgram *program, const char *name,
                                size_t length);
const char *kest_nearest_member(KestProgram *program, const KestType *type,
                                const char *name, size_t length);

// Error types compare equal to everything, so one bad annotation reports once
// rather than at every use of what it annotated.
// Whether a type is the narrower float, which is what decides rounding: `f32`
// and `f64` are different instructions because rounding to the narrower one is
// part of what the type means. Asked where a constant is worked out and where
// one is compiled, and it was two functions with one body -- the day either
// moved, a constant folded and a value compiled would have rounded differently
// and the same program would have answered two ways.
bool kest_is_narrow(const KestType *type);

// One of the language's `vec2`, `vec3` and `vec4`, which are structs with
// operators.
bool kest_is_vector(const KestType *type);

// Whether a function takes a block, and is therefore written into every place
// it is called rather than called.
bool kest_takes_a_block(const KestType *function);

// The field or the case of a type by its name, or NULL where it has none. What
// is looked at past the first is counted as work, since a program may have been
// written so that every name falls in one place.
const KestMember *kest_member_called(KestProgram *program, const KestType *type,
                                     const char *name, size_t length);
KestVariantType *kest_case_called(KestProgram *program, const KestType *type,
                                  const char *name, size_t length);

// Whether a constant was written as how many of something there are, by the
// last part of its name.
bool kest_counted_with(KestProgram *program, const KestSymbol *symbol);

// And whether it is a whole number with no sign, which decides which way a
// comparison, a shift and a widening go. Two bodies for that as well.
bool kest_is_unsigned(const KestType *type);

// Whether it is a number, whole or not: what arithmetic is done on.
bool kest_is_numeric(const KestType *type);

// Whether it is a float at all, which is what says arithmetic on it is the
// machine's floating instruction rather than its whole-number one.
bool kest_is_float(const KestType *type);

// And whether one value of it is a run of slots rather than one, which is what
// says a comparison of two of them walks memory and a hash of one does. Here
// rather than in a backend because both backends ask it, and the same question
// answered in two files is two answers the day either moves.
bool kest_is_a_run(const KestType *type);

bool kest_type_equal(const KestType *a, const KestType *b);

// What a constant is worth, worked out from what it is written as: a number, a
// truth or a piece of text, and arithmetic on those and on other constants.
// False when it is not one of those, and then `why` says which of the two ways
// it was not when there is one to name.
//
// One of these, because the compiler pushes the value and a `[T; N]` counts
// with it, and two would be two answers about one constant.
// How many slots it wrote, or nought when it is not one of those. A struct is
// a value laid out flat, so a constant that is one fills a slot per scalar in
// it and the caller says how much room it has.
// What a number becomes when it is read as a scalar of another kind. Two
// things a program can write and this compiler does in two places -- the
// machine runs one and the folder works out the other -- so they are one thing
// here rather than one each, and there is nothing to hold to each other.
//
// `kest_narrow_to` cuts an integer to a width, sign extended or zero extended,
// which is how every integer is kept in a slot. `kest_real_to_int` stops at the
// end of the width rather than leaving what C leaves undefined outside it, and
// answers nought for a number that is not one.
// What one value of this type is where memory is shared, which is also the
// width its arithmetic is cut to.
// Which of the kinds a layout can hold this type is read through. Written
// here rather than in the file beside the rest of the type questions, for
// the reason `kest_narrow_to` is: the machine runs one of these for
// every scalar of every element it packs or unpacks, and a call across a file
// for a switch was four per cent of `bench/rules.kest`.
static inline uint8_t kest_scalar_of(const KestType *type) {
    switch (type->tag) {
    case KEST_T_BOOL:
        return KEST_L_BOOL;
    case KEST_T_FLOAT:
        return type->width == 32 ? KEST_L_F32 : KEST_L_F64;
    case KEST_T_INT:
        switch (type->width) {
        case 8:
            return type->is_signed ? KEST_L_I8 : KEST_L_U8;
        case 16:
            return type->is_signed ? KEST_L_I16 : KEST_L_U16;
        case 32:
            return type->is_signed ? KEST_L_I32 : KEST_L_U32;
        default:
            return type->is_signed ? KEST_L_I64 : KEST_L_U64;
        }
    // A place in a store, which is a number rather than a machine word: the
    // slot it names and how many times that slot has been handed out, packed
    // into one. A host reads it through `integer`, and until it said so it was
    // one kind with the handles it is handed beside.
    case KEST_T_REF:
        return KEST_L_REF;
    // Bytes rather than a handle, which is the difference a host reading a
    // frame cannot make out of a width.
    case KEST_T_TEXT:
        return KEST_L_TEXT;
    // Which function of the program this is, which is a number: the machine
    // calls through it by reading `integer`, and a layout that said `word`
    // was telling a host to read that number as a pointer.
    case KEST_T_FN:
        return KEST_L_FN;
    // A set of named bits, at the width it was declared over: what it holds is
    // the bits it has names for, and a byte is a byte.
    case KEST_T_FLAGS:
        switch (type->width) {
        case 8:
            return KEST_L_FLAGS8;
        case 16:
            return KEST_L_FLAGS16;
        case 32:
            return KEST_L_FLAGS32;
        default:
            return KEST_L_FLAGS64;
        }
    default:
        return KEST_L_WORD;
    }
}

// And the one round of a mixer a number is hashed with, which is the machine's
// and the folder's alike: a constant that hashes a number is worked out where
// it is written and has to answer what the machine would have. The number
// standing for a value, over the same parts that decide whether two of them are
// equal. The machine asks it of what is on its stack and the folder asks it of
// what it worked out, and they are one walk rather than two.
uint64_t kest_hash_value(const KestType *type, const KestValue *slots);

uint64_t kest_mix(uint64_t bits);

// Written here rather than beside the rest of them, and written once. The
// machine runs one of these for every `+`, `-` and `*` on a number narrower
// than a slot, and a call across a file for a switch of six cases cost more
// than the dispatch that reached it: a loop hop went from sixteen nanoseconds
// to twelve when this stopped being a call. `inline` alone is a suggestion
// the compiler declines inside the machine's loop, which is the one place it
// matters, so where it can be told it is.
//
// And an `i32`, the width a whole number is unless it says otherwise, is asked
// about before the switch and told to the compiler as the likely one: left in
// the switch, every `i32` a program narrowed went through a table of jumps,
// an indirect branch of its own beside the one that reached the instruction.
// Out of it, an `i32` add checks in a compare and a sign extension, which was
// a tenth of the instructions `bench/control.kest` runs.
#if KEST_GNU_C
#define KEST_NARROW_INLINE __attribute__((always_inline))
#define KEST_LIKELY(test) __builtin_expect(!!(test), 1)
#else
#define KEST_NARROW_INLINE
#define KEST_LIKELY(test) (test)
#endif
static inline KEST_NARROW_INLINE int64_t kest_narrow_to(uint16_t scalar,
                                                        int64_t value) {
    if (KEST_LIKELY(scalar == KEST_L_I32)) {
        return (int32_t)value;
    }
    switch (scalar) {
    case KEST_L_I8:
        return (int8_t)value;
    case KEST_L_I16:
        return (int16_t)value;
    case KEST_L_I32:
        return (int32_t)value;
    case KEST_L_BOOL:
    case KEST_L_U8:
        return (uint8_t)value;
    case KEST_L_U16:
        return (uint16_t)value;
    case KEST_L_U32:
        return (uint32_t)value;
    default:
        return value;
    }
}

// How many bits a whole number of this scalar has, which is as far as one
// can be shifted.
static inline KEST_NARROW_INLINE int64_t kest_scalar_bits(uint16_t scalar) {
    switch (scalar) {
    case KEST_L_I8:
    case KEST_L_U8:
    case KEST_L_FLAGS8:
        return 8;
    case KEST_L_I16:
    case KEST_L_U16:
    case KEST_L_FLAGS16:
        return 16;
    case KEST_L_I32:
    case KEST_L_U32:
    case KEST_L_FLAGS32:
        return 32;
    default:
        return 64;
    }
}

// Set on the width a narrowing names when what it narrows is a `u64`, whose
// numbers past the top of an `i64` sit in a slot with the top bit set: read
// as they are written, they would pass for negative numbers that fit.
#define KEST_NARROW_FROM_U64 0x100u

// Whether a number cut to a width is still the number, which is what makes
// a narrowing an overflow: every integer narrower than a slot is worked out
// in sixty-four bits, where its `+`, `-` and `*` cannot overflow, and is
// then cut. At the two widths of a slot there is nothing to cut, and a
// narrowing there is a change of sign: a `u64` fits when its top bit is
// clear, as does an `i64` from a `u64`.
static inline KEST_NARROW_INLINE bool kest_narrow_fits(uint16_t scalar,
                                                       int64_t value) {
    if (KEST_LIKELY(scalar == KEST_L_I32)) {
        return (int32_t)value == value;
    }
    if ((scalar & KEST_NARROW_FROM_U64) != 0) {
        if (value < 0) {
            return false;
        }
        scalar = (uint16_t)(scalar & ~KEST_NARROW_FROM_U64);
    }
    switch (scalar) {
    case KEST_L_I64:
        return true;
    case KEST_L_U64:
        return value >= 0;
    default:
        return kest_narrow_to(scalar, value) == value;
    }
}

// Which arithmetic `kest_arith_fits` works out.
typedef enum {
    KEST_ARITH_ADD,
    KEST_ARITH_SUB,
    KEST_ARITH_MUL,
} KestArith;

// `+`, `-` or `*` at a width, into `out`, and whether the answer is the
// number: false where it overflows, and then `out` is what wrapping would
// have left. The machine, the folder and the C this writes all ask this
// one, so a program overflows at the same operation however it is run.
static inline KEST_NARROW_INLINE bool kest_arith_fits(uint16_t scalar,
                                                      KestArith arith,
                                                      int64_t a, int64_t b,
                                                      int64_t *out) {
    uint64_t ua = (uint64_t)a;
    uint64_t ub = (uint64_t)b;
    if (KEST_LIKELY(scalar == KEST_L_I32)) {
        uint64_t whole = arith == KEST_ARITH_ADD   ? ua + ub
                         : arith == KEST_ARITH_SUB ? ua - ub
                                                   : ua * ub;
        *out = (int32_t)(int64_t)whole;
        return *out == (int64_t)whole;
    }
    switch (scalar) {
    case KEST_L_I64:
#if KEST_GNU_C
        switch (arith) {
        case KEST_ARITH_ADD:
            return !__builtin_add_overflow(a, b, out);
        case KEST_ARITH_SUB:
            return !__builtin_sub_overflow(a, b, out);
        case KEST_ARITH_MUL:
            return !__builtin_mul_overflow(a, b, out);
        }
        return false;
#else
        switch (arith) {
        case KEST_ARITH_ADD:
            *out = (int64_t)(ua + ub);
            return b >= 0 ? a <= INT64_MAX - b : a >= INT64_MIN - b;
        case KEST_ARITH_SUB:
            *out = (int64_t)(ua - ub);
            return b >= 0 ? a >= INT64_MIN + b : a <= INT64_MAX + b;
        case KEST_ARITH_MUL:
            *out = (int64_t)(ua * ub);
            if (a == 0 || b == 0) {
                return true;
            }
            if (a > 0) {
                return b > 0 ? a <= INT64_MAX / b : b >= INT64_MIN / a;
            }
            return b > 0 ? a >= INT64_MIN / b : a >= INT64_MAX / b;
        }
        return false;
#endif
    case KEST_L_U64:
        switch (arith) {
        case KEST_ARITH_ADD:
            *out = (int64_t)(ua + ub);
            return ua + ub >= ua;
        case KEST_ARITH_SUB:
            *out = (int64_t)(ua - ub);
            return ua >= ub;
        case KEST_ARITH_MUL:
            *out = (int64_t)(ua * ub);
            return ua == 0 || ub <= UINT64_MAX / ua;
        }
        return false;
    default: {
        // Narrower than a slot: worked out whole and then cut, and the cut
        // is where it overflows. A product of two `u32`s reaches past
        // `INT64_MAX`, which is why this is unsigned arithmetic.
        uint64_t whole = arith == KEST_ARITH_ADD   ? ua + ub
                         : arith == KEST_ARITH_SUB ? ua - ub
                                                   : ua * ub;
        *out = kest_narrow_to(scalar, (int64_t)whole);
        return *out == (int64_t)whole;
    }
    }
}

// What a slot of this kind is called in a message.

int64_t kest_real_to_int(uint16_t scalar, double value);

// How many bytes two texts of at least `most` begin with that are the same.
int64_t kest_text_alike(const char *left, const char *right, int64_t most);

// Where one piece of text stands to another: below nought, nought, or above,
// the way the bytes stand, which is an order that is the same everywhere
// rather than one that depends on where the program is run. How far it
// had to read comes back in `read`, because what comparing costs is how far it
// got and the machine charges for that -- two long pieces that differ in the
// first byte are cheap and two that are the same are not. A generated file
// passes nothing for `read`: it has no budget to charge.
int64_t kest_text_order(const char *left, int64_t left_length,
                        const char *right, int64_t right_length, int64_t *read);

// The `f32` nearest to a whole number. A `double` holds every one of thirty-two
// bits, and one of sixty-four would be rounded into it and again out of it,
// which next to half way between two is another `f32`.
static inline double kest_whole_to_f32(uint16_t scalar, int64_t value) {
    return scalar == KEST_L_U64 ? (double)(float)(uint64_t)value
                                : (double)(float)value;
}

// Where `kest_real_to_int` stops for a width: a number strictly between the
// two is converted as C converts it, which is that function's middle case, and
// the other backend writes that case where it is used. False for a `u64`,
// which is converted another way.
bool kest_real_bounds(uint16_t scalar, double *low, double *high);

// What an expression is worth, worked out where it is written, in as many slots
// as the value takes. Nought when it is not worked out here, and then `why`
// says what stopped it and `never` says which of the two kinds of stop it was:
// what was written cannot be worked out -- made of itself, divided by nought --
// or the language does not work this kind of thing out at all, which a choice
// and a call into a program are. A reader is told either way; a tool sorting
// refusals needs them under two codes, because one is a mistake to fix and the
// other is a rule to write around. `never` may be NULL.
uint32_t kest_fold_const(KestProgram *program, const KestExpr *expr,
                         KestValue *out, uint32_t room, const char **why,
                         bool *never);

// Whether a value of this type can be written as text, which is what a hole in
// a string holds and what the command line prints when it calls something.
// Only what has one obvious spelling: a struct has several and the author
// knows which one they meant. `without` names the type that has none, for the
// message. One rule, because the compiler refusing one and the command line
// printing one would be two answers.
bool kest_type_has_text(const KestType *type, const KestType **without);

// Whether anything in this type is a pointer into the machine's own memory:
// a piece of text, a handle to an array or a store, a reference, a function
// value. Those are what a lend cannot carry -- the bytes are the host's, and a
// pointer in them is one the machine can neither vouch for nor take back.
// `what` names the one that is, for the message.
bool kest_type_holds_own(const KestType *type, const KestType **what);

// The kinds of thing the machine keeps that a value can hold. An array and a
// store are one kind, since either holds others.
#define KEST_INSIDE_TEXT 1u
#define KEST_INSIDE_HANDLE 2u
#define KEST_INSIDE_OTHER 4u
#define KEST_INSIDE_ALL 7u
#define KEST_INSIDE_KINDS 3u

// What a value of a type holds, by those kinds.
typedef struct {
    // Itself, and not inside an array or a store it holds.
    uint8_t itself;
    // Inside an array or a store it holds itself, and inside those in them at
    // any depth.
    uint8_t first;
    uint8_t further;
    // Which arrays and stores those are, a bit for each type: the ones it holds
    // itself, and the ones inside them. Two types may share a bit, so a bit in
    // common says that they may be one type and none says that they are not.
    uint64_t itself_types;
    uint64_t within_types;
    // Those inside them by how far in: right inside, inside those, and further.
    uint64_t inner_types[3];
} KestInside;

// Those `level` in, nought being the ones it holds itself and three the ones as
// far in as that and further.
#define KEST_INSIDE_LEVELS 4u
uint64_t kest_inside_types(const KestInside *held, uint32_t level);

// And those `level` in that something put into one of a type in `into` may be,
// or may have in it.
uint64_t kest_inside_put(const KestInside *held, uint64_t into, uint32_t level);

// Which kinds the arrays and stores `level` in hold, where one of a type in
// `into` is no further in than those: what is put there may be put into them.
unsigned kest_inside_holds(const KestInside *held, uint64_t into,
                           uint32_t level);

// The answers for the types that were asked about. Each is worked out once,
// with those of all it reaches, so asking costs what the types are and not how
// many ways there are through them.
typedef struct KestInsideOne KestInsideOne;
typedef struct {
    // Where the answers are, and room to work one out in, which is given back.
    // `starved` once there was no room, and every answer after is anything.
    KestArena *arena;
    KestArena *work;
    bool starved;
    KestInsideOne *items;
    uint32_t count;
    uint32_t room;
    uint32_t *slots;
    uint32_t mask;
} KestInsides;

// What a value of `type` holds. Anything, where there is no type or no room to
// find out.
KestInside kest_inside(KestInsides *insides, const KestType *type);

// Where a walk from something to what is inside it has been. Two arrays may
// hold one another, and so may any number of them in a ring, so such a walk
// ends where it is back at `mark`. That is moved on to where the walk stands
// after one step, two more, four more and so on, so a ring is gone round a few
// times at the most, and none of it has to be written down.
typedef struct {
    uint32_t mark;
    uint32_t steps;
    uint32_t until;
} KestRound;

// Whether a walk that comes to `at` has been round, begun with a `KestRound` of
// noughts.
bool kest_been_round(KestRound *round, uint32_t at);

// Which kinds the arrays and stores of the types in `into` take, of those that
// something holds.
unsigned kest_inside_taken(KestInside held, uint64_t into);

// The bit that an array or a store, which `tag` says, of `element` goes by.
uint64_t kest_inside_bit(KestTypeTag tag, const KestType *element);

// The spelling used in diagnostics: `i32`, `[Player]`, `ref<Npc>?`.
KEST_MUST_READ const char *kest_type_name(KestArena *arena,
                                          const KestType *type);

// The declared types a fold has met, in the order it met them, so that one met
// again -- a struct holding an array of itself, or two fields of one shape --
// is folded as which one it was rather than walked again. Start it zeroed;
// `kest_type_walk_free` gives back what it grew.
typedef struct {
    const KestType **met;
    size_t count;
    size_t room;
    // How many of them have what they hold folded.
    size_t folded;
} KestTypeWalk;

// Everything a type is made of folded into `*mark`: the whole graph reachable
// from it, not only its name -- every field of a struct and its name, every
// case of an enum or a set of bits with what each carries, the element of a
// handle, and what a function type takes, gives and promises. A declared type
// met before in the same walk is folded as its place in `walk`, so a type that
// reaches itself is folded once and the fold ends. A layout's mark says how a
// value is laid out and not what a handle in it points at or what a function
// in it is, and a host holding two programs to one shape needs every bit of
// it. False when there was no room to remember a type, and then `*mark` says
// nothing.
KEST_MUST_READ bool kest_type_mark(uint64_t *mark, const KestType *type,
                                   KestTypeWalk *walk);
void kest_type_walk_free(KestTypeWalk *walk);
// Whether a name it gave back is one: false for the one it gives when there was
// no room to write it, which reads as `?` and is no type's.
bool kest_type_named(const char *name);

// The same, cut where a reader stops reading, for a message that names a type
// it cannot promise is short.
KEST_MUST_READ const char *kest_type_name_read(KestArena *arena,
                                               const KestType *type);

// Whether the file imported the module at this whole path, and if it did, that
// the import was written to: a function reached through a value's type rather
// than through the word in front of it.
bool kest_import_by_path(KestProgram *program, const char *module,
                         size_t length);

// What a program writes instead of a name the library had and has not, said
// as a sentence, or NULL for one it never had. `alias` is the word the file
// wrote in front of it.
const char *kest_retired(KestProgram *program, const char *alias,
                         size_t alias_length, const char *name, size_t length);

// Prints what was resolved, for seeing what the checker built.
// What the program holds, for a person. The file that was named is written out
// in full and what it imported is a line each, because a reader came for the
// one in front of them; `--json` holds all of it either way. False when there
// was no room to work out all of it, and then what was written is not the
// program's and is not to be shown.
KEST_MUST_READ bool kest_program_dump(const KestProgram *program,
                                      KestArena *arena, const char *root,
                                      FILE *out);

// The same, as JSON: what a tool asks when it wants to know what is in a
// program rather than what is wrong with one.
// What the promises' proof found about every body in this program, written for
// a person: one line each, saying what it reaches and what it could promise and
// does not. There are no durations in it -- a count of instructions is not a
// time, and one printed as though it were is a number nobody measured.
void kest_program_costs(const KestProgram *program, FILE *out);

// False as the one above is.
KEST_MUST_READ bool kest_program_dump_json(const KestProgram *program,
                                           KestArena *arena, FILE *out);

#endif
