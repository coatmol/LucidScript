#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lucid
{

    enum class TypeKind : std::uint8_t
    {
        None = 0,
        Bool = 1,
        Int = 2,
        Float = 3,
        String = 4
    };

    const char *type_name(TypeKind type);
    bool is_numeric(TypeKind type);
    bool is_abi_type(TypeKind type);
    bool is_abi_return(TypeKind type);
    bool parse_type_name(const std::string &name, TypeKind &out_type);

    // Module type index. 0-4 match TypeKind. Further indexes live in section 10.
    // In memory the index is 16-bit; on disk every existing type slot is one byte,
    // so a module holds at most 256 types.
    struct TypeId
    {
        std::uint16_t value = 0;

        constexpr TypeId() = default;
        constexpr explicit TypeId(std::uint16_t raw) : value(raw) {}
        constexpr TypeId(TypeKind kind) : value(static_cast<std::uint16_t>(kind)) {}

        constexpr bool operator==(TypeId other) const
        {
            return value == other.value;
        }
        constexpr bool operator!=(TypeId other) const
        {
            return value != other.value;
        }
        constexpr bool operator==(TypeKind kind) const
        {
            return value == static_cast<std::uint16_t>(kind);
        }
        constexpr bool operator!=(TypeKind kind) const
        {
            return value != static_cast<std::uint16_t>(kind);
        }
    };

    constexpr bool operator==(TypeKind kind, TypeId id)
    {
        return id == kind;
    }
    constexpr bool operator!=(TypeKind kind, TypeId id)
    {
        return id != kind;
    }

    constexpr TypeId kTypeNone{0};
    constexpr TypeId kTypeBool{1};
    constexpr TypeId kTypeInt{2};
    constexpr TypeId kTypeFloat{3};
    constexpr TypeId kTypeString{4};
    constexpr std::uint16_t kTypePrimitiveCount = 5;
    constexpr std::uint16_t kMaxModuleTypes = 256;
    constexpr std::uint16_t kStructMaxWords = 8;

    inline bool is_primitive(TypeId id)
    {
        return id.value <= static_cast<std::uint16_t>(TypeKind::String);
    }

    inline TypeKind primitive_kind(TypeId id)
    {
        return static_cast<TypeKind>(id.value);
    }

    inline bool is_numeric(TypeId id)
    {
        return id == TypeKind::Int || id == TypeKind::Float;
    }

    const char *type_name(TypeId id);

    enum class TypeForm : std::uint8_t
    {
        Primitive = 0,
        Optional = 1,
        Result = 2,
        Tuple = 3,
        Struct = 4,
        Enum = 5,
        Array = 6,
        Map = 7,
        Class = 8,
        Function = 9,
        Handle = 10,
        Variant = 11 // named enum with optional payload type per member (None = no payload)
    };

    struct ConstantValue
    {
        TypeId type = kTypeNone;
        std::int64_t integer = 0;
        double floating = 0.0;
        bool boolean = false;
        std::string string;
        std::uint16_t tag = 0;
        std::vector<std::uint64_t> words;
        std::vector<ConstantValue> items;

        static ConstantValue int_value(std::int64_t value);
        static ConstantValue float_value(double value);
        static ConstantValue bool_value(bool value);
        static ConstantValue string_value(std::string value);
        static ConstantValue none_value();
    };

    struct AttributeArgValue
    {
        std::string name;
        ConstantValue value;
    };

    struct AttributeValue
    {
        std::uint32_t type_index = 0;
        std::vector<AttributeArgValue> args;
    };

    struct AttributeTypeDecl
    {
        std::string name;
        std::vector<std::string> param_names;
        std::vector<TypeId> param_types;
    };

    struct ParamRecord
    {
        std::string name;
        bool has_default = false;
        ConstantValue default_value;
        std::vector<AttributeValue> attributes;
    };

    struct StructFieldDesc
    {
        std::string name;
        TypeId type = kTypeNone;
        std::uint16_t word_offset = 0;
        std::uint16_t word_count = 0;
        std::vector<AttributeValue> attributes;
        std::vector<std::string> formerly;
    };

    struct ModuleType
    {
        TypeForm form = TypeForm::Primitive;
        TypeKind primitive = TypeKind::None;
        std::string name;
        std::vector<TypeId> children;
        std::vector<StructFieldDesc> fields;
        std::vector<std::string> members;
        std::uint16_t word_count = 0;
        std::uint16_t base = 0xFFFF;
        std::vector<std::uint16_t> methods;
        std::vector<AttributeValue> attributes;
        std::vector<std::string> formerly;
        std::vector<std::vector<AttributeValue>> member_attributes;
        std::vector<std::vector<std::string>> member_formerly;
        bool exported = false;
    };

    struct FunctionSig
    {
        std::vector<TypeId> params;
        TypeId ret = kTypeNone;

        bool operator==(const FunctionSig &other) const
        {
            return params == other.params && ret == other.ret;
        }
    };

    enum class Op : std::uint8_t
    {
        Nop = 0,

        PushConst = 1,
        PushBool = 2,
        LoadLocal = 3,
        StoreLocal = 4,
        LoadState = 5,
        StoreState = 6,
        Pop = 7,

        AddInt = 8,
        SubInt = 9,
        MulInt = 10,
        DivInt = 11, // floor division
        ModInt = 12, // floor remainder
        NegInt = 13,

        AddFloat = 14,
        SubFloat = 15,
        MulFloat = 16,
        DivFloat = 17,
        NegFloat = 18,

        AddString = 19,

        EqInt = 20,
        NeInt = 21,
        LtInt = 22,
        LeInt = 23,
        GtInt = 24,
        GeInt = 25,

        EqFloat = 26,
        NeFloat = 27,
        LtFloat = 28,
        LeFloat = 29,
        GtFloat = 30,
        GeFloat = 31,

        EqBool = 32,
        NeBool = 33,
        EqString = 34,
        NeString = 35,

        NotBool = 36,

        Jump = 37,
        JumpIfFalse = 38,
        JumpIfTrue = 39,

        Call = 40,
        CallHost = 41,

        Return = 42,
        ReturnNone = 43,

        IntToFloat = 44,

        LtString = 45,
        LeString = 46,
        GtString = 47,
        GeString = 48,

        Dup = 49,
        NewStruct = 50,
        GetField = 51,
        MakeEnum = 52,
        EqValue = 53,
        NeValue = 54,
        MakeSome = 55,
        MakeNone = 56,
        IsNone = 57,
        UnwrapOpt = 58,
        MakeOk = 59,
        MakeErr = 60,
        IsOk = 61,
        UnwrapOk = 62,
        ReturnIfErr = 63,
        MakeTuple = 64,
        GetTuple = 65,
        NewArray = 66,
        ArrayGet = 67,
        ArraySet = 68,
        ArrayPush = 69,
        ArrayLen = 70,
        NewMap = 71,
        MapGet = 72,
        MapSet = 73,
        MapGetOpt = 74,
        MapLen = 75,
        MapKeyAt = 76,
        MapValueAt = 77,
        Assert = 78,
        StringLen = 79,
        StringGet = 80,
        NewObject = 81,
        GetObjectField = 82,
        SetObjectField = 83,
        CallMethod = 84,
        NewClosure = 85,
        CallValue = 86,
        RenewCell = 87,
        Wait = 88,
        MakeVariant = 89,
        TestVariant = 90,
        UnpackVariant = 91
    };

    constexpr std::uint32_t kFunctionFlagCells = 1;

    const char *op_name(Op op);
    bool op_has_operand(Op op);

    struct Instruction
    {
        Op op = Op::Nop;
        std::uint8_t flags = 0;
        std::uint16_t a = 0;
        std::uint32_t b = 0;
    };

    struct LineInfo
    {
        std::uint32_t line = 0;
        std::uint32_t column = 0;
    };

    struct StateField
    {
        std::string name;
        TypeId type = kTypeNone;
        ConstantValue default_value;
        bool has_default = false;
        bool serializable = true;
        bool abi_compatible = true;
        std::vector<std::string> formerly;
        std::vector<AttributeValue> attributes;
    };

    struct HostImport
    {
        std::string name;
        FunctionSig signature;
        std::vector<ParamRecord> parameters;
        std::vector<AttributeValue> attributes;
    };

    struct Export
    {
        std::string name;
        std::uint32_t function = 0;
    };

    struct LocalDebug
    {
        std::string name;
        TypeId type = kTypeNone;
        std::uint32_t slot = 0;
        std::uint32_t start = 0;
        std::uint32_t end = 0;
    };

    struct Function
    {
        std::string name;
        FunctionSig signature;
        std::vector<TypeId> locals;
        std::uint32_t code_offset = 0;
        std::uint32_t code_count = 0;
        std::uint32_t max_stack = 0;
        std::uint32_t flags = 0;
        std::vector<LineInfo> lines;
        std::uint16_t source_index = 0;
        std::vector<LocalDebug> local_debug;
        std::vector<std::uint16_t> cell_slots;
        std::vector<std::uint16_t> capture_slots;
        std::vector<std::uint16_t> capture_from;
        std::vector<AttributeValue> attributes;
        std::vector<std::string> formerly;
        std::vector<ParamRecord> parameters;
    };

    struct Module
    {
        std::uint16_t format_major = 1;
        std::uint16_t format_minor = 0;
        std::uint32_t flags = 0;
        std::string name;
        std::string source_hash;
        std::vector<std::string> sources;
        std::vector<StateField> states;
        std::vector<HostImport> imports;
        std::vector<Export> exports;
        std::vector<Function> functions;
        std::vector<ConstantValue> constants;
        std::vector<Instruction> code;
        std::vector<ModuleType> types;
        std::vector<AttributeTypeDecl> attribute_types;
    };

    void init_primitive_types(Module &module);
    bool type_index_valid(const Module &module, TypeId id);
    TypeForm type_form(const Module &module, TypeId id);
    std::string type_name(const Module &module, TypeId id);
    bool is_abi_type(const Module &module, TypeId id);
    bool is_abi_return(const Module &module, TypeId id);
    bool is_serializable_type(const Module &module, TypeId id);
    bool is_class_type(const Module &module, TypeId id);
    bool is_function_type(const Module &module, TypeId id);
    bool is_subclass(const Module &module, TypeId actual, TypeId expected);

    struct DiagnosticEdit
    {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::string replacement;
    };

    struct DiagnosticNote
    {
        std::string label;
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
    };

    struct Diagnostic
    {
        bool valid = false;
        std::string severity = "error";
        std::string code = "error";
        std::string message;
        std::string explanation;
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        std::vector<DiagnosticNote> notes;
        std::vector<DiagnosticEdit> suggestions;
        std::string source_name; // internal source analysis provenance
    };

    // Limits applied by the loader so that hostile modules cannot force
    // unbounded allocation before validation.
    struct ModuleLimits
    {
        std::size_t max_file_bytes = 256u * 1024u * 1024u;
        std::size_t max_string_bytes = 16u * 1024u * 1024u;
        std::uint32_t max_sources = 4096;
        std::uint32_t max_states = 65536;
        std::uint32_t max_imports = 65536;
        std::uint32_t max_exports = 65536;
        std::uint32_t max_functions = 65536;
        std::uint32_t max_constants = 1000000;
        std::uint32_t max_code = 4000000;
        std::uint32_t max_locals = 65536;
        std::uint32_t max_stack = 65536;
        std::uint32_t max_sections = 64;
    };

    bool is_valid_utf8(const std::string &text);
    std::string utf8_sanitize(const std::string &text);

} // namespace lucid
