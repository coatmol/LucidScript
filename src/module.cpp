#include "module.hpp"

namespace lucid
{

    const char *type_name(TypeKind type)
    {
        switch (type)
        {
        case TypeKind::None:
            return "None";
        case TypeKind::Bool:
            return "Bool";
        case TypeKind::Int:
            return "Int";
        case TypeKind::Float:
            return "Float";
        case TypeKind::String:
            return "String";
        }
        return "<invalid>";
    }

    bool is_numeric(TypeKind type)
    {
        return type == TypeKind::Int || type == TypeKind::Float;
    }

    bool is_abi_type(TypeKind type)
    {
        switch (type)
        {
        case TypeKind::None:
        case TypeKind::Bool:
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::String:
            return true;
        default:
            return false;
        }
    }

    bool is_abi_return(TypeKind type)
    {
        return is_abi_type(type);
    }

    const char *type_name(TypeId id)
    {
        if (!is_primitive(id))
        {
            return "<type>";
        }
        return type_name(primitive_kind(id));
    }

    bool parse_type_name(const std::string &name, TypeKind &out_type)
    {
        if (name == "None")
        {
            out_type = TypeKind::None;
            return true;
        }
        if (name == "Bool")
        {
            out_type = TypeKind::Bool;
            return true;
        }
        if (name == "Int")
        {
            out_type = TypeKind::Int;
            return true;
        }
        if (name == "Float")
        {
            out_type = TypeKind::Float;
            return true;
        }
        if (name == "String")
        {
            out_type = TypeKind::String;
            return true;
        }
        return false;
    }

    const char *op_name(Op op)
    {
        switch (op)
        {
        case Op::Nop:
            return "Nop";
        case Op::PushConst:
            return "PushConst";
        case Op::PushBool:
            return "PushBool";
        case Op::LoadLocal:
            return "LoadLocal";
        case Op::StoreLocal:
            return "StoreLocal";
        case Op::LoadState:
            return "LoadState";
        case Op::StoreState:
            return "StoreState";
        case Op::Pop:
            return "Pop";
        case Op::AddInt:
            return "AddInt";
        case Op::SubInt:
            return "SubInt";
        case Op::MulInt:
            return "MulInt";
        case Op::DivInt:
            return "DivInt";
        case Op::ModInt:
            return "ModInt";
        case Op::NegInt:
            return "NegInt";
        case Op::AddFloat:
            return "AddFloat";
        case Op::SubFloat:
            return "SubFloat";
        case Op::MulFloat:
            return "MulFloat";
        case Op::DivFloat:
            return "DivFloat";
        case Op::NegFloat:
            return "NegFloat";
        case Op::AddString:
            return "AddString";
        case Op::EqInt:
            return "EqInt";
        case Op::NeInt:
            return "NeInt";
        case Op::LtInt:
            return "LtInt";
        case Op::LeInt:
            return "LeInt";
        case Op::GtInt:
            return "GtInt";
        case Op::GeInt:
            return "GeInt";
        case Op::EqFloat:
            return "EqFloat";
        case Op::NeFloat:
            return "NeFloat";
        case Op::LtFloat:
            return "LtFloat";
        case Op::LeFloat:
            return "LeFloat";
        case Op::GtFloat:
            return "GtFloat";
        case Op::GeFloat:
            return "GeFloat";
        case Op::EqBool:
            return "EqBool";
        case Op::NeBool:
            return "NeBool";
        case Op::EqString:
            return "EqString";
        case Op::NeString:
            return "NeString";
        case Op::NotBool:
            return "NotBool";
        case Op::Jump:
            return "Jump";
        case Op::JumpIfFalse:
            return "JumpIfFalse";
        case Op::JumpIfTrue:
            return "JumpIfTrue";
        case Op::Call:
            return "Call";
        case Op::CallHost:
            return "CallHost";
        case Op::Return:
            return "Return";
        case Op::ReturnNone:
            return "ReturnNone";
        case Op::IntToFloat:
            return "IntToFloat";
        case Op::LtString:
            return "LtString";
        case Op::LeString:
            return "LeString";
        case Op::GtString:
            return "GtString";
        case Op::GeString:
            return "GeString";
        case Op::Dup:
            return "Dup";
        case Op::NewStruct:
            return "NewStruct";
        case Op::GetField:
            return "GetField";
        case Op::MakeEnum:
            return "MakeEnum";
        case Op::EqValue:
            return "EqValue";
        case Op::NeValue:
            return "NeValue";
        case Op::MakeSome:
            return "MakeSome";
        case Op::MakeNone:
            return "MakeNone";
        case Op::IsNone:
            return "IsNone";
        case Op::UnwrapOpt:
            return "UnwrapOpt";
        case Op::MakeOk:
            return "MakeOk";
        case Op::MakeErr:
            return "MakeErr";
        case Op::IsOk:
            return "IsOk";
        case Op::UnwrapOk:
            return "UnwrapOk";
        case Op::ReturnIfErr:
            return "ReturnIfErr";
        case Op::MakeTuple:
            return "MakeTuple";
        case Op::GetTuple:
            return "GetTuple";
        case Op::NewArray:
            return "NewArray";
        case Op::ArrayGet:
            return "ArrayGet";
        case Op::ArraySet:
            return "ArraySet";
        case Op::ArrayPush:
            return "ArrayPush";
        case Op::ArrayLen:
            return "ArrayLen";
        case Op::NewMap:
            return "NewMap";
        case Op::MapGet:
            return "MapGet";
        case Op::MapSet:
            return "MapSet";
        case Op::MapGetOpt:
            return "MapGetOpt";
        case Op::MapLen:
            return "MapLen";
        case Op::MapKeyAt:
            return "MapKeyAt";
        case Op::MapValueAt:
            return "MapValueAt";
        case Op::Assert:
            return "Assert";
        case Op::StringLen:
            return "StringLen";
        case Op::StringGet:
            return "StringGet";
        case Op::NewObject:
            return "NewObject";
        case Op::GetObjectField:
            return "GetObjectField";
        case Op::SetObjectField:
            return "SetObjectField";
        case Op::CallMethod:
            return "CallMethod";
        case Op::NewClosure:
            return "NewClosure";
        case Op::CallValue:
            return "CallValue";
        case Op::RenewCell:
            return "RenewCell";
        case Op::Wait:
            return "Wait";
        case Op::MakeVariant:
            return "MakeVariant";
        case Op::TestVariant:
            return "TestVariant";
        case Op::UnpackVariant:
            return "UnpackVariant";
        }
        return "<invalid>";
    }

    bool op_has_operand(Op op)
    {
        switch (op)
        {
        case Op::PushConst:
        case Op::LoadLocal:
        case Op::StoreLocal:
        case Op::LoadState:
        case Op::StoreState:
        case Op::Jump:
        case Op::JumpIfFalse:
        case Op::JumpIfTrue:
        case Op::Call:
        case Op::CallHost:
        case Op::NewStruct:
        case Op::GetField:
        case Op::MakeEnum:
        case Op::EqValue:
        case Op::NeValue:
        case Op::MakeSome:
        case Op::MakeNone:
        case Op::IsNone:
        case Op::UnwrapOpt:
        case Op::MakeOk:
        case Op::MakeErr:
        case Op::IsOk:
        case Op::UnwrapOk:
        case Op::ReturnIfErr:
        case Op::MakeTuple:
        case Op::GetTuple:
        case Op::NewArray:
        case Op::ArrayGet:
        case Op::ArraySet:
        case Op::ArrayPush:
        case Op::ArrayLen:
        case Op::NewMap:
        case Op::MapGet:
        case Op::MapSet:
        case Op::MapGetOpt:
        case Op::MapLen:
        case Op::MapKeyAt:
        case Op::MapValueAt:
        case Op::Assert:
        case Op::NewObject:
        case Op::GetObjectField:
        case Op::SetObjectField:
        case Op::CallMethod:
        case Op::NewClosure:
        case Op::CallValue:
        case Op::RenewCell:
        case Op::MakeVariant:
        case Op::TestVariant:
        case Op::UnpackVariant:
            return true;
        case Op::Wait:
            return false;
        default:
            return false;
        }
    }

    ConstantValue ConstantValue::int_value(std::int64_t value)
    {
        ConstantValue c;
        c.type = TypeKind::Int;
        c.integer = value;
        return c;
    }

    ConstantValue ConstantValue::float_value(double value)
    {
        ConstantValue c;
        c.type = TypeKind::Float;
        c.floating = value;
        return c;
    }

    ConstantValue ConstantValue::bool_value(bool value)
    {
        ConstantValue c;
        c.type = TypeKind::Bool;
        c.boolean = value;
        return c;
    }

    ConstantValue ConstantValue::string_value(std::string value)
    {
        ConstantValue c;
        c.type = TypeKind::String;
        c.string = std::move(value);
        return c;
    }

    ConstantValue ConstantValue::none_value()
    {
        ConstantValue c;
        c.type = TypeKind::None;
        return c;
    }

    bool is_valid_utf8(const std::string &text)
    {
        const unsigned char *bytes = reinterpret_cast<const unsigned char *>(text.data());
        std::size_t size = text.size();
        std::size_t i = 0;
        while (i < size)
        {
            unsigned char c = bytes[i];
            if (c <= 0x7F)
            {
                i += 1;
                continue;
            }
            std::size_t extra = 0;
            std::uint32_t cp = 0;
            if ((c & 0xE0) == 0xC0)
            {
                extra = 1;
                cp = c & 0x1F;
                if (cp < 2)
                {
                    return false; // overlong
                }
            }
            else if ((c & 0xF0) == 0xE0)
            {
                extra = 2;
                cp = c & 0x0F;
            }
            else if ((c & 0xF8) == 0xF0)
            {
                extra = 3;
                cp = c & 0x07;
            }
            else
            {
                return false;
            }
            if (i + extra >= size)
            {
                return false;
            }
            for (std::size_t k = 1; k <= extra; ++k)
            {
                unsigned char cont = bytes[i + k];
                if ((cont & 0xC0) != 0x80)
                {
                    return false;
                }
                cp = (cp << 6) | (cont & 0x3F);
            }
            if (extra == 2 && cp < 0x800)
            {
                return false;
            }
            if (extra == 3 && cp < 0x10000)
            {
                return false;
            }
            if (cp > 0x10FFFF)
            {
                return false;
            }
            if (cp >= 0xD800 && cp <= 0xDFFF)
            {
                return false;
            }
            i += extra + 1;
        }
        return true;
    }

    std::string utf8_sanitize(const std::string &text)
    {
        if (is_valid_utf8(text))
        {
            return text;
        }
        std::string out;
        out.reserve(text.size());
        const unsigned char *bytes = reinterpret_cast<const unsigned char *>(text.data());
        for (std::size_t i = 0; i < text.size();)
        {
            unsigned char c = bytes[i];
            if (c <= 0x7F)
            {
                out.push_back(static_cast<char>(c));
                ++i;
                continue;
            }
            std::size_t extra = 0;
            if ((c & 0xE0) == 0xC0)
            {
                extra = 1;
            }
            else if ((c & 0xF0) == 0xE0)
            {
                extra = 2;
            }
            else if ((c & 0xF8) == 0xF0)
            {
                extra = 3;
            }
            if (extra == 0 || i + extra >= text.size())
            {
                out.push_back('?');
                ++i;
                continue;
            }
            bool ok = true;
            for (std::size_t k = 1; k <= extra; ++k)
            {
                if ((bytes[i + k] & 0xC0) != 0x80)
                {
                    ok = false;
                    break;
                }
            }
            if (!ok)
            {
                out.push_back('?');
                ++i;
                continue;
            }
            out.append(text, i, extra + 1);
            i += extra + 1;
        }
        return out;
    }

    void init_primitive_types(Module &module)
    {
        module.types.clear();
        const TypeKind kinds[] = {TypeKind::None, TypeKind::Bool, TypeKind::Int,
                                  TypeKind::Float, TypeKind::String};
        for (TypeKind kind : kinds)
        {
            ModuleType desc;
            desc.form = TypeForm::Primitive;
            desc.primitive = kind;
            desc.name = type_name(kind);
            module.types.push_back(std::move(desc));
        }
    }

    bool type_index_valid(const Module &module, TypeId id)
    {
        return id.value < module.types.size();
    }

    TypeForm type_form(const Module &module, TypeId id)
    {
        if (!type_index_valid(module, id))
        {
            return TypeForm::Primitive;
        }
        return module.types[id.value].form;
    }

    namespace
    {
        std::string display_type(const Module &module, TypeId id, int depth)
        {
            if (!type_index_valid(module, id) || depth > 32)
            {
                return "<invalid>";
            }
            const ModuleType &desc = module.types[id.value];
            switch (desc.form)
            {
            case TypeForm::Primitive:
                return type_name(desc.primitive);
            case TypeForm::Optional:
                if (desc.children.size() != 1)
                {
                    return "<invalid>?";
                }
                return display_type(module, desc.children[0], depth + 1) + "?";
            case TypeForm::Result:
                if (desc.children.size() != 2)
                {
                    return "Result<?, ?>";
                }
                return "Result<" + display_type(module, desc.children[0], depth + 1) + ", " +
                       display_type(module, desc.children[1], depth + 1) + ">";
            case TypeForm::Tuple:
            {
                std::string text = "(";
                for (std::size_t i = 0; i < desc.children.size(); ++i)
                {
                    if (i > 0)
                    {
                        text += ", ";
                    }
                    text += display_type(module, desc.children[i], depth + 1);
                    text.push_back(',');
                }
                text.push_back(')');
                return text;
            }
            case TypeForm::Struct:
            case TypeForm::Enum:
            case TypeForm::Variant:
            case TypeForm::Class:
                return desc.name.empty() ? std::string("<unnamed>") : desc.name;
            case TypeForm::Array:
                if (desc.children.size() != 1)
                {
                    return "Array<?>";
                }
                return "Array<" + display_type(module, desc.children[0], depth + 1) + ">";
            case TypeForm::Map:
                if (desc.children.size() != 2)
                {
                    return "Map<?, ?>";
                }
                return "Map<" + display_type(module, desc.children[0], depth + 1) + ", " +
                       display_type(module, desc.children[1], depth + 1) + ">";
            case TypeForm::Function:
            {
                if (desc.children.empty())
                {
                    return "(?) -> ?";
                }
                std::string text = "(";
                for (std::size_t i = 0; i + 1 < desc.children.size(); ++i)
                {
                    if (i > 0)
                    {
                        text += ", ";
                    }
                    text += display_type(module, desc.children[i], depth + 1);
                }
                text += ") -> ";
                text += display_type(module, desc.children.back(), depth + 1);
                return text;
            }
            case TypeForm::Handle:
                return "Handle<" + (desc.name.empty() ? std::string("?") : desc.name) + ">";
            }
            return "<invalid>";
        }

        bool serializable_rec(const Module &module, TypeId id, int depth)
        {
            if (!type_index_valid(module, id) || depth > 32)
            {
                return false;
            }
            const ModuleType &desc = module.types[id.value];
            switch (desc.form)
            {
            case TypeForm::Primitive:
            case TypeForm::Struct:
            case TypeForm::Enum:
                return true;
            case TypeForm::Class:
            case TypeForm::Variant:
            case TypeForm::Function:
            case TypeForm::Handle:
                return false;
            case TypeForm::Optional:
                return desc.children.size() == 1 &&
                       serializable_rec(module, desc.children[0], depth + 1);
            case TypeForm::Tuple:
                for (TypeId child : desc.children)
                {
                    if (!serializable_rec(module, child, depth + 1))
                    {
                        return false;
                    }
                }
                return true;
            case TypeForm::Result:
                return false;
            case TypeForm::Array:
                return desc.children.size() == 1 &&
                       serializable_rec(module, desc.children[0], depth + 1);
            case TypeForm::Map:
                return desc.children.size() == 2 &&
                       serializable_rec(module, desc.children[0], depth + 1) &&
                       serializable_rec(module, desc.children[1], depth + 1);
            }
            return false;
        }
    } // namespace

    std::string type_name(const Module &module, TypeId id)
    {
        return display_type(module, id, 0);
    }

    namespace
    {
        bool contains_specialized_struct(const Module &module, TypeId id, bool (&seen)[kMaxModuleTypes])
        {
            if (id.value >= kMaxModuleTypes || !type_index_valid(module, id)) return true;
            if (seen[id.value]) return false;
            seen[id.value] = true;
            const auto &desc = module.types[id.value];
            if (desc.form != TypeForm::Struct) return false;
            if (desc.name.find('<') != std::string::npos) return true;
            for (const auto &field : desc.fields)
                if (contains_specialized_struct(module, field.type, seen)) return true;
            return false;
        }
    }

    bool is_abi_type(const Module &module, TypeId id)
    {
        if (!type_index_valid(module, id)) return false;
        TypeForm form = module.types[id.value].form;
        bool seen[kMaxModuleTypes]{};
        return form == TypeForm::Primitive || form == TypeForm::Handle ||
               (form == TypeForm::Struct && !contains_specialized_struct(module, id, seen));
    }

    bool is_abi_return(const Module &module, TypeId id)
    {
        return is_abi_type(module, id);
    }

    bool is_serializable_type(const Module &module, TypeId id)
    {
        return serializable_rec(module, id, 0);
    }

    bool is_class_type(const Module &module, TypeId id)
    {
        return type_index_valid(module, id) && module.types[id.value].form == TypeForm::Class;
    }

    bool is_function_type(const Module &module, TypeId id)
    {
        return type_index_valid(module, id) && module.types[id.value].form == TypeForm::Function &&
               !module.types[id.value].children.empty();
    }

    bool is_subclass(const Module &module, TypeId actual, TypeId expected)
    {
        if (!is_class_type(module, actual) || !is_class_type(module, expected))
        {
            return false;
        }
        TypeId cursor = actual;
        for (int guard = 0; guard < 64; ++guard)
        {
            if (cursor == expected)
            {
                return true;
            }
            std::uint16_t base = module.types[cursor.value].base;
            if (base == 0xFFFF || !type_index_valid(module, TypeId{base}))
            {
                return false;
            }
            cursor = TypeId{base};
        }
        return false;
    }

} // namespace lucid
