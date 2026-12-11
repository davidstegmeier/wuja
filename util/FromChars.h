#pragma once

// std::from_chars for a float or a double, on every platform (and std::to_chars's fixed form for a double and its shortest
// form for a float, below). Apple's C++ library has the floating-point overloads only
// on newer macOS than the plugin's macOS 11, so with LLVM's library the text is read by strtod_l / strtof_l in the "C"
// locale instead: the same answers (the whole number, a '.' as its point whatever locale the host set, no leading
// space or '+', out of range reported and the value left alone), no allocation, safe on the audio thread. Texts of 64
// characters or more are refused there (no number this code reads comes near).
#include <charconv>
#include <system_error>

#if defined(_LIBCPP_VERSION)   // LLVM's library (Apple's): the floating-point overloads may be missing
 #include <cerrno>
 #include <cmath>
 #include <cstdio>
 #include <cstdlib>
 #include <cstring>
 #include <locale.h>
 #if defined(__APPLE__)
  #include <xlocale.h>
 #endif
#endif

namespace portable
{
#if defined(_LIBCPP_VERSION)
    namespace detail
    {
        inline locale_t cLocale() noexcept
        {
            static const locale_t c = newlocale (LC_ALL_MASK, "C", nullptr);
            return c;
        }

        template <typename Float, typename Parse>
        std::from_chars_result fromChars (const char* first, const char* last, Float& value, Parse parse) noexcept
        {
            char text[64];
            const auto length = (size_t) (last - first);
            if (length == 0 || length >= sizeof (text) || first[0] == ' ' || first[0] == '+' || first[0] == '\t'
                || first[0] == '\n' || first[0] == '\r' || first[0] == '\f' || first[0] == '\v')
                return { first, std::errc::invalid_argument };
            std::memcpy (text, first, length);
            text[length] = '\0';
            for (size_t i = 0; i < length; ++i)   // no hex: from_chars reads "0x1" as "0", and so does this
                if (text[i] == 'x' || text[i] == 'X')
                {
                    text[i] = '\0';
                    break;
                }
            char* end = nullptr;
            errno = 0;
            const Float parsed = parse (text, &end, cLocale());
            if (end == text)
                return { first, std::errc::invalid_argument };
            if (errno == ERANGE)
                return { first + (end - text), std::errc::result_out_of_range };
            value = parsed;
            return { first + (end - text), std::errc() };
        }
    }

    inline std::from_chars_result fromChars (const char* first, const char* last, double& value) noexcept
    {
        return detail::fromChars (first, last, value, [] (const char* t, char** e, locale_t c) { return strtod_l (t, e, c); });
    }

    inline std::from_chars_result fromChars (const char* first, const char* last, float& value) noexcept
    {
        return detail::fromChars (first, last, value, [] (const char* t, char** e, locale_t c) { return strtof_l (t, e, c); });
    }

    // std::to_chars (first, last, value, std::chars_format::fixed, decimals) (macOS 13.3 and later only): snprintf_l's
    // "%.*f" in the "C" locale, correctly rounded as to_chars is. No terminating zero is counted in the result.
    inline std::to_chars_result toCharsFixed (char* first, char* last, double value, int decimals) noexcept
    {
        char text[512];
        const int length = snprintf_l (text, sizeof (text), detail::cLocale(), "%.*f", decimals, value);
        if (length < 0 || length >= (int) sizeof (text) || length > last - first)
            return { last, std::errc::value_too_large };
        std::memcpy (first, text, (size_t) length);
        return { first + length, std::errc() };
    }

    // std::to_chars (first, last, value) for a float (macOS 13.3 and later only): the fewest significant digits that read
    // back to the same float, written fixed or scientific, whichever is shorter (fixed on a tie), as to_chars writes them.
    // The digits are "%.*e"'s, correctly rounded, at the first precision that reads back; to_chars's own shortest digits
    // could in rare cases at a power of two be another string of as many digits, never a different float.
    inline std::to_chars_result toCharsShortest (char* first, char* last, float value) noexcept
    {
        char text[64];
        size_t length = 0;
        auto put = [&] (char c) { if (length < sizeof (text)) text[length++] = c; };
        if (std::signbit (value))
            put ('-');
        if (std::isnan (value) || std::isinf (value) || value == 0.0f)
        {
            for (const char* t = std::isnan (value) ? "nan" : std::isinf (value) ? "inf" : "0"; *t != 0; ++t)
                put (*t);
        }
        else
        {
            char e[32];
            int precision = 0;
            for (; precision < 9; ++precision)
            {
                snprintf_l (e, sizeof (e), detail::cLocale(), "%.*e", precision, (double) std::fabs (value));
                if (strtof_l (e, nullptr, detail::cLocale()) == std::fabs (value))
                    break;
            }
            char digits[16];
            int count = 0;
            const char* c = e;
            for (; *c != 'e'; ++c)
                if (*c >= '0' && *c <= '9')
                    digits[count++] = *c;
            const int exponent = std::atoi (c + 1);
            while (count > 1 && digits[count - 1] == '0')
                --count;

            char fixed[64], scientific[32];
            int fixedLength = 0, scientificLength = 0;
            if (exponent >= count - 1)   // a whole number: written exactly, as to_chars does (as many digits either way)
                fixedLength = snprintf_l (fixed, sizeof (fixed), detail::cLocale(), "%.0f", (double) std::fabs (value));
            else if (exponent >= 0)   // the point among the digits
            {
                for (int i = 0; i < count; ++i)
                {
                    fixed[fixedLength++] = digits[i];
                    if (i == exponent) fixed[fixedLength++] = '.';
                }
            }
            else   // "0.", zeros, the digits
            {
                fixed[fixedLength++] = '0';
                fixed[fixedLength++] = '.';
                for (int i = 0; i < -exponent - 1 && fixedLength < (int) sizeof (fixed) - 16; ++i) fixed[fixedLength++] = '0';
                for (int i = 0; i < count; ++i) fixed[fixedLength++] = digits[i];
            }
            scientific[scientificLength++] = digits[0];
            if (count > 1)
            {
                scientific[scientificLength++] = '.';
                for (int i = 1; i < count; ++i) scientific[scientificLength++] = digits[i];
            }
            scientificLength += snprintf_l (scientific + scientificLength, sizeof (scientific) - (size_t) scientificLength,
                                            detail::cLocale(), "e%c%02d", exponent < 0 ? '-' : '+', std::abs (exponent));
            const bool useFixed = fixedLength <= scientificLength;
            for (int i = 0; i < (useFixed ? fixedLength : scientificLength); ++i)
                put (useFixed ? fixed[i] : scientific[i]);
        }
        if ((std::ptrdiff_t) length > last - first)
            return { last, std::errc::value_too_large };
        std::memcpy (first, text, length);
        return { first + length, std::errc() };
    }
#else
    inline std::from_chars_result fromChars (const char* first, const char* last, double& value) noexcept
    {
        return std::from_chars (first, last, value);
    }

    inline std::from_chars_result fromChars (const char* first, const char* last, float& value) noexcept
    {
        return std::from_chars (first, last, value);
    }

    inline std::to_chars_result toCharsFixed (char* first, char* last, double value, int decimals) noexcept
    {
        return std::to_chars (first, last, value, std::chars_format::fixed, decimals);
    }

    inline std::to_chars_result toCharsShortest (char* first, char* last, float value) noexcept
    {
        return std::to_chars (first, last, value);
    }
#endif
}
