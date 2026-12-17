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
            return true;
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

} // namespace lucid
