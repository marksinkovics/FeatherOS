#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// NOLINTBEGIN(bugprone-std-namespace-modification)
namespace FEATHEROS_STD_NAMESPACE
{

streambuf::~streambuf() = default;
ios_base::~ios_base() = default;
ios::~ios() = default;
ostream::~ostream() = default;
istream::~istream() = default;
iostream::~iostream() = default;

streamsize streambuf::xsgetn(char* target, streamsize count)
{
    streamsize done = 0;
    while (done < count)
    {
        if (gptr_ < egptr_)
        {
            streamsize chunk = egptr_ - gptr_;
            if (chunk > count - done)
                chunk = count - done;
            memcpy(target + done, gptr_, static_cast<size_t>(chunk));
            gptr_ += chunk;
            done += chunk;
        }
        else
        {
            int_type c = uflow();
            if (c == traits_type::eof())
                break;
            target[done++] = static_cast<char>(c);
        }
    }
    return done;
}

streambuf::int_type streambuf::uflow()
{
    int_type c = underflow();
    if (c == traits_type::eof())
        return c;
    return traits_type::to_int_type(*gptr_++);
}

streamsize streambuf::xsputn(const char* source, streamsize count)
{
    streamsize done = 0;
    while (done < count)
    {
        if (pptr_ < epptr_)
        {
            streamsize chunk = epptr_ - pptr_;
            if (chunk > count - done)
                chunk = count - done;
            memcpy(pptr_, source + done, static_cast<size_t>(chunk));
            pptr_ += chunk;
            done += chunk;
        }
        else
        {
            if (overflow(traits_type::to_int_type(source[done])) == traits_type::eof())
                break;
            done++;
        }
    }
    return done;
}

namespace
{

class StdioBuf : public streambuf
{
public:
    explicit StdioBuf(FILE* file) : file_(file) {}

protected:
    int_type underflow() override
    {
        int c = getc(file_);
        if (c == EOF)
            return traits_type::eof();
        ungetc(c, file_);
        return c;
    }
    int_type uflow() override
    {
        int c = getc(file_);
        return c == EOF ? traits_type::eof() : c;
    }
    int_type pbackfail(int_type c) override
    {
        if (c == traits_type::eof())
            return c;
        return ungetc(c, file_) == EOF ? traits_type::eof() : c;
    }
    int_type overflow(int_type c) override
    {
        if (c == traits_type::eof())
            return traits_type::not_eof(c);
        return fputc(c, file_) == EOF ? traits_type::eof() : c;
    }
    streamsize xsputn(const char* source, streamsize count) override
    {
        return static_cast<streamsize>(fwrite(source, 1, static_cast<size_t>(count), file_));
    }
    streamsize xsgetn(char* target, streamsize count) override
    {
        return static_cast<streamsize>(fread(target, 1, static_cast<size_t>(count), file_));
    }
    int sync() override
    {
        return fflush(file_);
    }

private:
    FILE* file_;
};

int g_initCount = 0;
alignas(StdioBuf) char g_inBuf[sizeof(StdioBuf)];
alignas(StdioBuf) char g_outBuf[sizeof(StdioBuf)];
alignas(StdioBuf) char g_errBuf[sizeof(StdioBuf)];

// The stream objects live in raw storage under the symbols of std::cin and friends, as
// libstdc++ does, so that Init can construct them before any other static initializer runs.
extern char cinStorage[sizeof(istream)] asm("_ZSt3cin");
extern char coutStorage[sizeof(ostream)] asm("_ZSt4cout");
extern char cerrStorage[sizeof(ostream)] asm("_ZSt4cerr");
extern char clogStorage[sizeof(ostream)] asm("_ZSt4clog");
} // namespace

extern "C"
{
    alignas(16) char _ZSt3cin[sizeof(istream) + 64];
    alignas(16) char _ZSt4cout[sizeof(ostream) + 64];
    alignas(16) char _ZSt4cerr[sizeof(ostream) + 64];
    alignas(16) char _ZSt4clog[sizeof(ostream) + 64];
}

ios_base::Init::Init()
{
    if (g_initCount++ != 0)
        return;
    auto* in = new (g_inBuf) StdioBuf(stdin);
    auto* out = new (g_outBuf) StdioBuf(stdout);
    auto* err = new (g_errBuf) StdioBuf(stderr);
    auto* cinObject = new (cinStorage) istream(in);
    auto* coutObject = new (coutStorage) ostream(out);
    auto* cerrObject = new (cerrStorage) ostream(err);
    new (clogStorage) ostream(err);
    cinObject->tie(coutObject);
    cerrObject->tie(coutObject);
    cerrObject->setf(ios_base::unitbuf);
}

ios_base::Init::~Init()
{
    if (--g_initCount != 0)
        return;
    cout.flush();
    cerr.flush();
}

namespace
{

constexpr size_t NumberLimit = 1100;

bool IsSpace(int c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

} // namespace

void ostream::Pad(const char* text, size_t length, bool numeric)
{
    sentry guard(*this);
    if (!guard)
        return;
    streamsize width = this->width();
    size_t padding = width > static_cast<streamsize>(length) ? width - length : 0;
    fmtflags adjust = flags() & adjustfield;
    bool failed = false;
    auto fill = [&](size_t count)
    {
        for (; count && !failed; count--)
            if (rdbuf()->sputc(this->fill()) == traits_type::eof())
                failed = true;
    };
    auto put = [&](const char* part, size_t count)
    {
        if (!failed && count &&
            rdbuf()->sputn(part, static_cast<streamsize>(count)) != static_cast<streamsize>(count))
            failed = true;
    };
    if (adjust == left)
    {
        put(text, length);
        fill(padding);
    }
    else if (adjust == internal && numeric)
    {
        size_t prefix = 0;
        if (length && (text[0] == '-' || text[0] == '+'))
            prefix = 1;
        if (length > prefix + 1 && text[prefix] == '0' && (text[prefix + 1] | 32) == 'x')
            prefix += 2;
        put(text, prefix);
        fill(padding);
        put(text + prefix, length - prefix);
    }
    else
    {
        fill(padding);
        put(text, length);
    }
    this->width(0);
    if (failed)
        setstate(badbit);
}

ostream& ostream::Signed(long long value, unsigned bits)
{
    char digits[80];
    char* end = digits + sizeof(digits);
    char* at = end;
    fmtflags base = flags() & basefield;
    bool negative = false;
    unsigned long long magnitude;
    if (base == hex || base == oct)
    {
        magnitude = static_cast<unsigned long long>(value);
        if (bits < 64)
            magnitude &= (1ULL << bits) - 1;
    }
    else
    {
        negative = value < 0;
        magnitude = negative ? 0ULL - static_cast<unsigned long long>(value)
                             : static_cast<unsigned long long>(value);
    }
    unsigned radix = base == hex ? 16 : base == oct ? 8 : 10;
    const char* alphabet = (flags() & uppercase) ? "0123456789ABCDEF" : "0123456789abcdef";
    do
    {
        *--at = alphabet[magnitude % radix];
        magnitude /= radix;
    } while (magnitude);
    bool zero = *at == '0' && end - at == 1;
    char text[100];
    size_t length = 0;
    if (negative)
        text[length++] = '-';
    else if ((flags() & showpos) && radix == 10)
        text[length++] = '+';
    if ((flags() & showbase) && !zero)
    {
        if (radix == 16)
        {
            text[length++] = '0';
            text[length++] = (flags() & uppercase) ? 'X' : 'x';
        }
        else if (radix == 8)
            text[length++] = '0';
    }
    memcpy(text + length, at, static_cast<size_t>(end - at));
    length += static_cast<size_t>(end - at);
    Pad(text, length, true);
    return *this;
}

ostream& ostream::Unsigned(unsigned long long value)
{
    if ((flags() & basefield) == hex || (flags() & basefield) == oct)
        return Signed(static_cast<long long>(value), 64);
    char digits[40];
    char* end = digits + sizeof(digits);
    char* at = end;
    do
    {
        *--at = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value);
    char text[48];
    size_t length = 0;
    if (flags() & showpos)
        text[length++] = '+';
    memcpy(text + length, at, static_cast<size_t>(end - at));
    length += static_cast<size_t>(end - at);
    Pad(text, length, true);
    return *this;
}

ostream& ostream::Float(double value)
{
    char format[16];
    size_t at = 0;
    format[at++] = '%';
    if (flags() & showpos)
        format[at++] = '+';
    if (flags() & showpoint)
        format[at++] = '#';
    format[at++] = '.';
    format[at++] = '*';
    fmtflags kind = flags() & floatfield;
    bool upper = flags() & uppercase;
    if (kind == fixed)
        format[at++] = upper ? 'F' : 'f';
    else if (kind == scientific)
        format[at++] = upper ? 'E' : 'e';
    else if (kind == (fixed | scientific))
        format[at++] = upper ? 'A' : 'a';
    else
        format[at++] = upper ? 'G' : 'g';
    format[at] = '\0';
    char text[NumberLimit];
    int precision = static_cast<int>(this->precision());
    if (precision > 400)
        precision = 400;
    if (kind == (fixed | scientific))
        precision = -1;
    int length = precision < 0 ? snprintf(text, sizeof(text), "%a", value)
                               : snprintf(text, sizeof(text), format, precision, value);
    if (length < 0)
    {
        setstate(badbit);
        return *this;
    }
    if (static_cast<size_t>(length) >= sizeof(text))
        length = sizeof(text) - 1;
    Pad(text, static_cast<size_t>(length), true);
    return *this;
}

ostream& ostream::operator<<(bool value)
{
    if (flags() & boolalpha)
    {
        const char* text = value ? "true" : "false";
        Pad(text, strlen(text), false);
        return *this;
    }
    return Unsigned(value ? 1 : 0);
}

ostream& ostream::operator<<(const void* value)
{
    fmtflags saved = flags();
    setf(hex, basefield);
    setf(showbase);
    Unsigned(reinterpret_cast<unsigned long long>(value));
    flags(saved);
    return *this;
}

ostream& ostream::operator<<(streambuf* buffer)
{
    sentry guard(*this);
    if (!guard)
        return *this;
    bool any = false;
    if (buffer)
    {
        streambuf::int_type c;
        while ((c = buffer->sbumpc()) != streambuf::traits_type::eof())
        {
            any = true;
            if (rdbuf()->sputc(static_cast<char>(c)) == streambuf::traits_type::eof())
            {
                setstate(badbit);
                return *this;
            }
        }
    }
    if (!any)
        setstate(failbit);
    return *this;
}

ostream& ostream::put(char c)
{
    sentry guard(*this);
    if (guard && rdbuf()->sputc(c) == traits_type::eof())
        setstate(badbit);
    return *this;
}

ostream& ostream::write(const char* source, streamsize count)
{
    sentry guard(*this);
    if (guard && rdbuf()->sputn(source, count) != count)
        setstate(badbit);
    return *this;
}

ostream& ostream::flush()
{
    if (rdbuf() && rdbuf()->pubsync() == -1)
        setstate(badbit);
    return *this;
}

streampos ostream::tellp()
{
    if (fail())
        return -1;
    return rdbuf()->pubseekoff(0, ios_base::cur, ios_base::out);
}

ostream& ostream::seekp(streampos position)
{
    if (!fail() && rdbuf()->pubseekpos(position, ios_base::out) == -1)
        setstate(failbit);
    return *this;
}

ostream& ostream::seekp(streamoff offset, ios_base::seekdir way)
{
    if (!fail() && rdbuf()->pubseekoff(offset, way, ios_base::out) == -1)
        setstate(failbit);
    return *this;
}

ostream& operator<<(ostream& stream, char c)
{
    stream.Pad(&c, 1, false);
    return stream;
}
ostream& operator<<(ostream& stream, signed char c)
{
    return stream << static_cast<char>(c);
}
ostream& operator<<(ostream& stream, unsigned char c)
{
    return stream << static_cast<char>(c);
}
ostream& operator<<(ostream& stream, const char* text)
{
    if (text == nullptr)
        stream.setstate(ios_base::badbit);
    else
        stream.Pad(text, strlen(text), false);
    return stream;
}
ostream& operator<<(ostream& stream, const signed char* text)
{
    return stream << reinterpret_cast<const char*>(text);
}
ostream& operator<<(ostream& stream, const unsigned char* text)
{
    return stream << reinterpret_cast<const char*>(text);
}

istream::sentry::sentry(istream& stream, bool noskip) : ok_(false)
{
    if (!stream.good())
    {
        stream.setstate(failbit);
        return;
    }
    if (stream.tie())
        stream.tie()->flush();
    if (!noskip && (stream.flags() & skipws))
    {
        streambuf* buffer = stream.rdbuf();
        int c;
        while ((c = buffer->sgetc()) != streambuf::traits_type::eof() && IsSpace(c))
            buffer->sbumpc();
        if (c == streambuf::traits_type::eof())
        {
            stream.setstate(failbit | eofbit);
            return;
        }
    }
    ok_ = true;
}

namespace
{

// Collects the characters of one number into text; false when none matched.
struct Token
{
    char text[NumberLimit];
    size_t length = 0;
    void Add(char c)
    {
        if (length + 1 < sizeof(text))
            text[length++] = c;
    }
};

bool Take(streambuf* buffer, Token& token, const char* allowed)
{
    int c = buffer->sgetc();
    if (c != streambuf::traits_type::eof() && c != 0 && strchr(allowed, c))
    {
        token.Add(static_cast<char>(c));
        buffer->sbumpc();
        return true;
    }
    return false;
}

size_t TakeAll(streambuf* buffer, Token& token, const char* allowed)
{
    size_t count = 0;
    while (Take(buffer, token, allowed))
        count++;
    return count;
}

} // namespace

template <class T> istream& istream::Integer(T& value)
{
    sentry guard(*this);
    if (!guard)
        return *this;
    streambuf* buffer = rdbuf();
    Token token;
    fmtflags base = flags() & basefield;
    Take(buffer, token, "+-");
    int radix = base == hex ? 16 : base == oct ? 8 : 10;
    size_t digits = 0;
    if (radix == 16)
    {
        if (Take(buffer, token, "0"))
        {
            digits = 1;
            if (Take(buffer, token, "xX"))
                digits = 0;
        }
    }
    digits += TakeAll(buffer, token,
                      radix == 16  ? "0123456789abcdefABCDEF"
                      : radix == 8 ? "01234567"
                                   : "0123456789");
    token.text[token.length] = '\0';
    if (digits == 0)
    {
        setstate(failbit | (buffer->sgetc() == streambuf::traits_type::eof() ? eofbit : 0));
        return *this;
    }
    errno = 0;
    bool overflow = false;
    if constexpr (static_cast<T>(-1) < static_cast<T>(0))
    {
        long long parsed = strtoll(token.text, nullptr, radix);
        if (errno == ERANGE || parsed < static_cast<long long>(numeric_limits<T>::min()) ||
            parsed > static_cast<long long>(numeric_limits<T>::max()))
        {
            overflow = true;
            parsed = parsed < 0 ? numeric_limits<T>::min() : numeric_limits<T>::max();
        }
        value = static_cast<T>(parsed);
    }
    else
    {
        unsigned long long parsed = strtoull(token.text, nullptr, radix);
        if (errno == ERANGE || parsed > static_cast<unsigned long long>(numeric_limits<T>::max()))
        {
            overflow = true;
            parsed = numeric_limits<T>::max();
        }
        value = static_cast<T>(parsed);
    }
    if (overflow)
        setstate(failbit);
    if (buffer->sgetc() == streambuf::traits_type::eof())
        setstate(eofbit);
    return *this;
}

istream& istream::operator>>(short& value)
{
    return Integer(value);
}
istream& istream::operator>>(unsigned short& value)
{
    return Integer(value);
}
istream& istream::operator>>(int& value)
{
    return Integer(value);
}
istream& istream::operator>>(unsigned& value)
{
    return Integer(value);
}
istream& istream::operator>>(long& value)
{
    return Integer(value);
}
istream& istream::operator>>(unsigned long& value)
{
    return Integer(value);
}
istream& istream::operator>>(long long& value)
{
    return Integer(value);
}
istream& istream::operator>>(unsigned long long& value)
{
    return Integer(value);
}

istream& istream::operator>>(bool& value)
{
    if (flags() & boolalpha)
    {
        sentry guard(*this);
        if (!guard)
            return *this;
        Token token;
        TakeAll(rdbuf(), token, "truefalse");
        token.text[token.length] = '\0';
        if (strcmp(token.text, "true") == 0)
            value = true;
        else if (strcmp(token.text, "false") == 0)
            value = false;
        else
            setstate(failbit);
        return *this;
    }
    unsigned short number = 0;
    Integer(number);
    if (!fail())
    {
        if (number > 1)
            setstate(failbit);
        else
            value = number != 0;
    }
    return *this;
}

istream& istream::operator>>(double& value)
{
    sentry guard(*this);
    if (!guard)
        return *this;
    streambuf* buffer = rdbuf();
    Token token;
    Take(buffer, token, "+-");
    size_t digits = TakeAll(buffer, token, "0123456789");
    if (Take(buffer, token, "."))
        digits += TakeAll(buffer, token, "0123456789");
    if (digits && Take(buffer, token, "eE"))
    {
        Take(buffer, token, "+-");
        if (TakeAll(buffer, token, "0123456789") == 0)
            digits = 0;
    }
    token.text[token.length] = '\0';
    if (digits == 0)
    {
        setstate(failbit | (buffer->sgetc() == streambuf::traits_type::eof() ? eofbit : 0));
        return *this;
    }
    value = strtod(token.text, nullptr);
    if (buffer->sgetc() == streambuf::traits_type::eof())
        setstate(eofbit);
    return *this;
}

istream& istream::operator>>(float& value)
{
    double wide = 0;
    *this >> wide;
    if (!fail())
        value = static_cast<float>(wide);
    return *this;
}
istream& istream::operator>>(void*& value)
{
    unsigned long long number = 0;
    fmtflags saved = flags();
    setf(hex, basefield);
    *this >> number;
    flags(saved);
    if (!fail())
        value = reinterpret_cast<void*>(number);
    return *this;
}
istream& istream::operator>>(streambuf* buffer)
{
    sentry guard(*this, true);
    if (!guard)
        return *this;
    bool any = false;
    streambuf::int_type c;
    while ((c = rdbuf()->sbumpc()) != streambuf::traits_type::eof())
    {
        any = true;
        if (buffer->sputc(static_cast<char>(c)) == streambuf::traits_type::eof())
            break;
    }
    if (!any)
        setstate(failbit);
    return *this;
}

istream::int_type istream::get()
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return traits_type::eof();
    int_type c = rdbuf()->sbumpc();
    if (c == traits_type::eof())
    {
        setstate(eofbit | failbit);
        return c;
    }
    count_ = 1;
    return c;
}

istream& istream::get(char& c)
{
    int_type value = get();
    if (value != traits_type::eof())
        c = static_cast<char>(value);
    return *this;
}

istream& istream::get(char* target, streamsize size, char delimiter)
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return *this;
    if (size <= 0)
    {
        setstate(failbit);
        return *this;
    }
    while (count_ < size - 1)
    {
        int_type c = rdbuf()->sgetc();
        if (c == traits_type::eof())
        {
            setstate(eofbit);
            break;
        }
        if (static_cast<char>(c) == delimiter)
            break;
        target[count_++] = static_cast<char>(c);
        rdbuf()->sbumpc();
    }
    target[count_] = '\0';
    if (count_ == 0)
        setstate(failbit);
    return *this;
}

istream& istream::get(streambuf& buffer, char delimiter)
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return *this;
    while (true)
    {
        int_type c = rdbuf()->sgetc();
        if (c == traits_type::eof())
        {
            setstate(eofbit);
            break;
        }
        if (static_cast<char>(c) == delimiter ||
            buffer.sputc(static_cast<char>(c)) == traits_type::eof())
            break;
        rdbuf()->sbumpc();
        count_++;
    }
    if (count_ == 0)
        setstate(failbit);
    return *this;
}

istream& istream::getline(char* target, streamsize size, char delimiter)
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return *this;
    while (true)
    {
        int_type c = rdbuf()->sbumpc();
        if (c == traits_type::eof())
        {
            setstate(eofbit | (count_ == 0 ? failbit : 0));
            break;
        }
        count_++;
        if (static_cast<char>(c) == delimiter)
            break;
        if (count_ >= size)
        {
            setstate(failbit);
            break;
        }
        target[count_ - 1] = static_cast<char>(c);
    }
    if (size > 0)
        target[count_ > 0 && !fail() ? count_ - 1 : (count_ < size ? count_ : size - 1)] = '\0';
    return *this;
}

istream& istream::ignore(streamsize count, int_type delimiter)
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return *this;
    while (count == numeric_limits<streamsize>::max() || count_ < count)
    {
        int_type c = rdbuf()->sbumpc();
        if (c == traits_type::eof())
        {
            setstate(eofbit);
            break;
        }
        count_++;
        if (delimiter != traits_type::eof() && c == delimiter)
            break;
    }
    return *this;
}

istream::int_type istream::peek()
{
    sentry guard(*this, true);
    if (!guard)
        return traits_type::eof();
    int_type c = rdbuf()->sgetc();
    if (c == traits_type::eof())
        setstate(eofbit);
    return c;
}

istream& istream::read(char* target, streamsize count)
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return *this;
    count_ = rdbuf()->sgetn(target, count);
    if (count_ != count)
        setstate(eofbit | failbit);
    return *this;
}

streamsize istream::readsome(char* target, streamsize count)
{
    count_ = 0;
    sentry guard(*this, true);
    if (!guard)
        return 0;
    streamsize available = rdbuf()->in_avail();
    if (available < 0)
    {
        setstate(eofbit);
        return 0;
    }
    count_ = rdbuf()->sgetn(target, available < count ? available : count);
    return count_;
}

istream& istream::putback(char c)
{
    count_ = 0;
    clear(rdstate() & ~eofbit);
    sentry guard(*this, true);
    if (guard && rdbuf()->sputbackc(c) == traits_type::eof())
        setstate(badbit);
    return *this;
}

istream& istream::unget()
{
    count_ = 0;
    clear(rdstate() & ~eofbit);
    sentry guard(*this, true);
    if (guard && rdbuf()->sungetc() == traits_type::eof())
        setstate(badbit);
    return *this;
}

int istream::sync()
{
    sentry guard(*this, true);
    if (!guard || rdbuf() == nullptr)
        return -1;
    if (rdbuf()->pubsync() == -1)
    {
        setstate(badbit);
        return -1;
    }
    return 0;
}

streampos istream::tellg()
{
    sentry guard(*this, true);
    if (fail())
        return -1;
    return rdbuf()->pubseekoff(0, ios_base::cur, ios_base::in);
}

istream& istream::seekg(streampos position)
{
    clear(rdstate() & ~eofbit);
    sentry guard(*this, true);
    if (guard && rdbuf()->pubseekpos(position, ios_base::in) == -1)
        setstate(failbit);
    return *this;
}

istream& istream::seekg(streamoff offset, ios_base::seekdir way)
{
    clear(rdstate() & ~eofbit);
    sentry guard(*this, true);
    if (guard && rdbuf()->pubseekoff(offset, way, ios_base::in) == -1)
        setstate(failbit);
    return *this;
}

istream& operator>>(istream& stream, char& c)
{
    istream::sentry guard(stream);
    if (!guard)
        return stream;
    int value = stream.rdbuf()->sbumpc();
    if (value == streambuf::traits_type::eof())
        stream.setstate(ios_base::eofbit | ios_base::failbit);
    else
        c = static_cast<char>(value);
    return stream;
}
istream& operator>>(istream& stream, signed char& c)
{
    return stream >> reinterpret_cast<char&>(c);
}
istream& operator>>(istream& stream, unsigned char& c)
{
    return stream >> reinterpret_cast<char&>(c);
}

istream& operator>>(istream& stream, char* target)
{
    istream::sentry guard(stream);
    if (!guard)
        return stream;
    streamsize limit = stream.width() > 0 ? stream.width() - 1 : numeric_limits<streamsize>::max();
    streamsize count = 0;
    int c;
    while (count < limit && (c = stream.rdbuf()->sgetc()) != streambuf::traits_type::eof() &&
           !IsSpace(c))
    {
        target[count++] = static_cast<char>(c);
        stream.rdbuf()->sbumpc();
    }
    target[count] = '\0';
    stream.width(0);
    if (count == 0)
        stream.setstate(ios_base::failbit);
    if (stream.rdbuf()->sgetc() == streambuf::traits_type::eof())
        stream.setstate(ios_base::eofbit);
    return stream;
}

istream& operator>>(istream& stream, string& target)
{
    istream::sentry guard(stream);
    if (!guard)
        return stream;
    target.clear();
    streamsize limit = stream.width() > 0 ? stream.width() : numeric_limits<streamsize>::max();
    streamsize count = 0;
    int c;
    while (count < limit && (c = stream.rdbuf()->sgetc()) != streambuf::traits_type::eof() &&
           !IsSpace(c))
    {
        target.push_back(static_cast<char>(c));
        stream.rdbuf()->sbumpc();
        count++;
    }
    stream.width(0);
    if (count == 0)
        stream.setstate(ios_base::failbit);
    if (stream.rdbuf()->sgetc() == streambuf::traits_type::eof())
        stream.setstate(ios_base::eofbit);
    return stream;
}

istream& getline(istream& stream, string& target, char delimiter)
{
    istream::sentry guard(stream, true);
    if (!guard)
        return stream;
    target.clear();
    size_t count = 0;
    while (true)
    {
        int c = stream.rdbuf()->sbumpc();
        if (c == streambuf::traits_type::eof())
        {
            stream.setstate(ios_base::eofbit | (count == 0 ? ios_base::failbit : 0));
            break;
        }
        count++;
        if (static_cast<char>(c) == delimiter)
            break;
        target.push_back(static_cast<char>(c));
    }
    return stream;
}

istream& ws(istream& stream)
{
    istream::sentry guard(stream, true);
    if (!guard)
        return stream;
    int c;
    while ((c = stream.rdbuf()->sgetc()) != streambuf::traits_type::eof() && IsSpace(c))
        stream.rdbuf()->sbumpc();
    if (c == streambuf::traits_type::eof())
        stream.setstate(ios_base::eofbit);
    return stream;
}

stringbuf::~stringbuf() = default;

void stringbuf::Setup()
{
    char* data = buffer_.data();
    if (mode_ & ios_base::in)
        setg(data, data, data + size_);
    if (mode_ & ios_base::out)
    {
        buffer_.resize(size_);
        data = buffer_.data();
        setp(data, data + size_);
        if (mode_ & (ios_base::ate | ios_base::app))
            pbump(static_cast<int>(size_));
        if (mode_ & ios_base::in)
            setg(data, data, data + size_);
    }
}

void stringbuf::Refresh()
{
    if (pptr() && static_cast<size_t>(pptr() - pbase()) > size_)
        size_ = static_cast<size_t>(pptr() - pbase());
    if ((mode_ & ios_base::in) && egptr() != nullptr)
    {
        char* data = eback();
        setg(data, gptr(), data + size_);
    }
}

string stringbuf::str() const
{
    size_t size = size_;
    if (pptr() && static_cast<size_t>(pptr() - pbase()) > size)
        size = static_cast<size_t>(pptr() - pbase());
    return buffer_.substr(0, size);
}

void stringbuf::str(const string& text)
{
    buffer_ = text;
    size_ = text.size();
    setg(nullptr, nullptr, nullptr);
    setp(nullptr, nullptr);
    Setup();
}

stringbuf::int_type stringbuf::underflow()
{
    Refresh();
    if (!(mode_ & ios_base::in) || gptr() == nullptr || gptr() >= egptr())
        return traits_type::eof();
    return traits_type::to_int_type(*gptr());
}

stringbuf::int_type stringbuf::pbackfail(int_type c)
{
    if (!(mode_ & ios_base::in) || gptr() == nullptr || gptr() == eback())
        return traits_type::eof();
    if (c == traits_type::eof())
    {
        gbump(-1);
        return traits_type::not_eof(c);
    }
    if (!(mode_ & ios_base::out) && !traits_type::eq(traits_type::to_char_type(c), gptr()[-1]))
        return traits_type::eof();
    gbump(-1);
    *gptr() = traits_type::to_char_type(c);
    return c;
}

stringbuf::int_type stringbuf::overflow(int_type c)
{
    if (!(mode_ & ios_base::out))
        return traits_type::eof();
    if (c == traits_type::eof())
        return traits_type::not_eof(c);
    Refresh();
    if (pptr() == epptr())
    {
        size_t offset = static_cast<size_t>(pptr() - pbase());
        size_t read = gptr() ? static_cast<size_t>(gptr() - eback()) : 0;
        buffer_.resize(buffer_.size() < 16 ? 32 : buffer_.size() * 2);
        char* data = buffer_.data();
        setp(data, data + buffer_.size());
        pbump(static_cast<int>(offset));
        if (mode_ & ios_base::in)
            setg(data, data + read, data + size_);
    }
    *pptr() = traits_type::to_char_type(c);
    pbump(1);
    return c;
}

stringbuf::pos_type stringbuf::seekoff(off_type offset, ios_base::seekdir way,
                                       ios_base::openmode which)
{
    Refresh();
    bool useIn = (which & ios_base::in) && (mode_ & ios_base::in);
    bool useOut = (which & ios_base::out) && (mode_ & ios_base::out);
    if (!useIn && !useOut)
        return pos_type(-1);
    if (useIn && useOut && way == ios_base::cur)
        return pos_type(-1);
    off_type base = way == ios_base::beg ? 0 : static_cast<off_type>(size_);
    if (way == ios_base::cur)
        base = useIn ? gptr() - eback() : pptr() - pbase();
    off_type target = base + offset;
    if (target < 0 || target > static_cast<off_type>(size_))
        return pos_type(-1);
    if (useIn)
        setg(eback(), eback() + target, eback() + size_);
    if (useOut)
        pbump(static_cast<int>(target - (pptr() - pbase())));
    return target;
}

stringbuf::pos_type stringbuf::seekpos(pos_type position, ios_base::openmode which)
{
    return seekoff(position, ios_base::beg, which);
}

streamsize stringbuf::showmanyc()
{
    Refresh();
    if (!(mode_ & ios_base::in) || gptr() == nullptr)
        return -1;
    return egptr() - gptr();
}

filebuf::~filebuf()
{
    close();
}

filebuf* filebuf::open(const char* name, ios_base::openmode mode)
{
    if (is_open())
        return nullptr;
    bool in = mode & ios_base::in;
    bool out = mode & ios_base::out;
    bool append = mode & ios_base::app;
    int flags;
    if (in && out)
        flags = O_RDWR | ((mode & ios_base::trunc) ? (O_CREAT | O_TRUNC) : 0) |
                (append ? (O_CREAT | O_APPEND) : 0);
    else if (out || append)
        flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    else if (in)
        flags = O_RDONLY;
    else
        return nullptr;
    fd_ = ::open(name, flags, 0666);
    if (fd_ < 0)
        return nullptr;
    mode_ = mode;
    state_ = State::Idle;
    if ((mode & ios_base::ate) && lseek(fd_, 0, SEEK_END) < 0)
    {
        close();
        return nullptr;
    }
    return this;
}

bool filebuf::Flush()
{
    if (state_ != State::Writing)
        return true;
    char* at = pbase();
    while (at < pptr())
    {
        ssize_t written = write(fd_, at, static_cast<size_t>(pptr() - at));
        if (written <= 0)
            return false;
        at += written;
    }
    setp(buffer_, buffer_ + Capacity);
    return true;
}

bool filebuf::DropRead()
{
    if (state_ != State::Reading)
        return true;
    off_t unread = egptr() - gptr();
    setg(nullptr, nullptr, nullptr);
    state_ = State::Idle;
    return unread == 0 || lseek(fd_, -unread, SEEK_CUR) >= 0;
}

filebuf* filebuf::close()
{
    if (!is_open())
        return nullptr;
    bool ok = Flush() && DropRead();
    setp(nullptr, nullptr);
    setg(nullptr, nullptr, nullptr);
    ok = (::close(fd_) == 0) && ok;
    fd_ = -1;
    state_ = State::Idle;
    return ok ? this : nullptr;
}

filebuf::int_type filebuf::underflow()
{
    if (!is_open() || !(mode_ & ios_base::in))
        return traits_type::eof();
    if (gptr() < egptr())
        return traits_type::to_int_type(*gptr());
    if (!Flush())
        return traits_type::eof();
    setp(nullptr, nullptr);
    ssize_t count = read(fd_, buffer_, Capacity);
    if (count <= 0)
    {
        state_ = State::Idle;
        setg(buffer_, buffer_, buffer_);
        return traits_type::eof();
    }
    state_ = State::Reading;
    setg(buffer_, buffer_, buffer_ + count);
    return traits_type::to_int_type(*gptr());
}

filebuf::int_type filebuf::pbackfail(int_type c)
{
    if (state_ != State::Reading || gptr() == eback())
        return traits_type::eof();
    gbump(-1);
    if (c != traits_type::eof())
        *gptr() = traits_type::to_char_type(c);
    return traits_type::not_eof(c);
}

filebuf::int_type filebuf::overflow(int_type c)
{
    if (!is_open() || !(mode_ & (ios_base::out | ios_base::app)))
        return traits_type::eof();
    if (state_ != State::Writing)
    {
        if (!DropRead())
            return traits_type::eof();
        state_ = State::Writing;
        setp(buffer_, buffer_ + Capacity);
    }
    if (pptr() == epptr() && !Flush())
        return traits_type::eof();
    if (c == traits_type::eof())
        return traits_type::not_eof(c);
    *pptr() = traits_type::to_char_type(c);
    pbump(1);
    return c;
}

int filebuf::sync()
{
    if (!is_open())
        return 0;
    if (!Flush())
        return -1;
    return 0;
}

streamsize filebuf::showmanyc()
{
    return state_ == State::Reading ? egptr() - gptr() : 0;
}

filebuf::pos_type filebuf::seekoff(off_type offset, ios_base::seekdir way, ios_base::openmode)
{
    if (!is_open())
        return pos_type(-1);
    if (!Flush())
        return pos_type(-1);
    if (state_ == State::Reading)
    {
        if (way == ios_base::cur)
            offset -= egptr() - gptr();
        setg(nullptr, nullptr, nullptr);
        state_ = State::Idle;
    }
    off_t result = lseek(fd_, offset,
                         way == ios_base::beg   ? SEEK_SET
                         : way == ios_base::cur ? SEEK_CUR
                                                : SEEK_END);
    return result < 0 ? pos_type(-1) : pos_type(result);
}

filebuf::pos_type filebuf::seekpos(pos_type position, ios_base::openmode which)
{
    return seekoff(position, ios_base::beg, which);
}

ostream& operator<<(ostream& stream, __put_time value)
{
    char text[256];
    size_t length = strftime(text, sizeof(text), value.format, value.time);
    if (length == 0)
    {
        stream.setstate(ios_base::failbit);
        return stream;
    }
    stream.write(text, static_cast<streamsize>(length));
    return stream;
}

namespace
{

bool ParseNumber(const char*& at, int digits, int low, int high, int& result)
{
    int value = 0;
    int seen = 0;
    while (seen < digits && *at >= '0' && *at <= '9')
    {
        value = value * 10 + (*at - '0');
        at++;
        seen++;
    }
    if (seen == 0 || value < low || value > high)
        return false;
    result = value;
    return true;
}

bool ParseTime(const char* text, const char* format, tm* time)
{
    static const char* const months[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                         "jul", "aug", "sep", "oct", "nov", "dec"};
    for (; *format; format++)
    {
        if (IsSpace(*format))
        {
            while (IsSpace(*text))
                text++;
            continue;
        }
        if (*format != '%')
        {
            if (*text++ != *format)
                return false;
            continue;
        }
        format++;
        int value = 0;
        switch (*format)
        {
        case 'Y':
            if (!ParseNumber(text, 4, 0, 9999, value))
                return false;
            time->tm_year = value - 1900;
            break;
        case 'y':
            if (!ParseNumber(text, 2, 0, 99, value))
                return false;
            time->tm_year = value < 69 ? value + 100 : value;
            break;
        case 'm':
            if (!ParseNumber(text, 2, 1, 12, value))
                return false;
            time->tm_mon = value - 1;
            break;
        case 'd':
        case 'e':
            while (*text == ' ')
                text++;
            if (!ParseNumber(text, 2, 1, 31, value))
                return false;
            time->tm_mday = value;
            break;
        case 'H':
            if (!ParseNumber(text, 2, 0, 23, value))
                return false;
            time->tm_hour = value;
            break;
        case 'M':
            if (!ParseNumber(text, 2, 0, 59, value))
                return false;
            time->tm_min = value;
            break;
        case 'S':
            if (!ParseNumber(text, 2, 0, 61, value))
                return false;
            time->tm_sec = value;
            break;
        case 'b':
        case 'B':
        {
            int found = -1;
            for (int month = 0; month < 12 && found < 0; month++)
                if ((text[0] | 32) == months[month][0] && (text[1] | 32) == months[month][1] &&
                    (text[2] | 32) == months[month][2])
                    found = month;
            if (found < 0)
                return false;
            time->tm_mon = found;
            text += 3;
            while ((*text | 32) >= 'a' && (*text | 32) <= 'z')
                text++;
            break;
        }
        case 'T':
            if (!ParseTime(text, "%H:%M:%S", time))
                return false;
            return true;
        case '%':
            if (*text++ != '%')
                return false;
            break;
        default:
            return false;
        }
    }
    return true;
}

} // namespace

istream& operator>>(istream& stream, __get_time value)
{
    istream::sentry guard(stream);
    if (!guard)
        return stream;
    string consumed;
    int c;
    while ((c = stream.rdbuf()->sgetc()) != streambuf::traits_type::eof() && !IsSpace(c) &&
           consumed.size() < 256)
    {
        consumed.push_back(static_cast<char>(c));
        stream.rdbuf()->sbumpc();
    }
    if (c == streambuf::traits_type::eof())
        stream.setstate(ios_base::eofbit);
    if (!ParseTime(consumed.c_str(), value.format, value.time))
        stream.setstate(ios_base::failbit);
    return stream;
}

ostream& operator<<(ostream& stream, __quoted value)
{
    string text(1, value.delimiter);
    for (char c : *value.text)
    {
        if (c == value.delimiter || c == value.escape)
            text.push_back(value.escape);
        text.push_back(c);
    }
    text.push_back(value.delimiter);
    stream.Pad(text.data(), text.size(), false);
    return stream;
}

istream& operator>>(istream& stream, __quoted value)
{
    string& target = *value.target;
    istream::sentry guard(stream);
    if (!guard)
        return stream;
    char c = 0;
    stream.get(c);
    if (c != value.delimiter)
    {
        stream.unget();
        stream >> target;
        return stream;
    }
    target.clear();
    while (stream.get(c))
    {
        if (c == value.escape)
        {
            if (!stream.get(c))
                break;
        }
        else if (c == value.delimiter)
            break;
        target.push_back(c);
    }
    return stream;
}

} // namespace FEATHEROS_STD_NAMESPACE
// NOLINTEND(bugprone-std-namespace-modification)
