"""Utility functions for text processing"""

# Cyrillic to Latin transliteration map
CYRILLIC_TO_LATIN = {
    'А': 'A', 'а': 'a',
    'Б': 'B', 'б': 'b',
    'В': 'V', 'в': 'v',
    'Г': 'G', 'г': 'g',
    'Д': 'D', 'д': 'd',
    'Е': 'E', 'е': 'e',
    'Ё': 'Yo', 'ё': 'yo',
    'Ж': 'Zh', 'ж': 'zh',
    'З': 'Z', 'з': 'z',
    'И': 'I', 'и': 'i',
    'Й': 'Y', 'й': 'y',
    'К': 'K', 'к': 'k',
    'Л': 'L', 'л': 'l',
    'М': 'M', 'м': 'm',
    'Н': 'N', 'н': 'n',
    'О': 'O', 'о': 'o',
    'П': 'P', 'п': 'p',
    'Р': 'R', 'р': 'r',
    'С': 'S', 'с': 's',
    'Т': 'T', 'т': 't',
    'У': 'U', 'у': 'u',
    'Ф': 'F', 'ф': 'f',
    'Х': 'H', 'х': 'h',
    'Ц': 'Ts', 'ц': 'ts',
    'Ч': 'Ch', 'ч': 'ch',
    'Ш': 'Sh', 'ш': 'sh',
    'Щ': 'Sch', 'щ': 'sch',
    'Ъ': '', 'ъ': '',
    'Ы': 'Y', 'ы': 'y',
    'Ь': '', 'ь': '',
    'Э': 'E', 'э': 'e',
    'Ю': 'Yu', 'ю': 'yu',
    'Я': 'Ya', 'я': 'ya',
}


def transliterate_cyrillic(text: str) -> str:
    """
    Transliterate Cyrillic characters to Latin for LCD display.
    Non-Cyrillic characters pass through unchanged.
    """
    result = []
    for char in text:
        if char in CYRILLIC_TO_LATIN:
            result.append(CYRILLIC_TO_LATIN[char])
        else:
            result.append(char)
    return ''.join(result)


def sanitize_for_lcd(text: str, max_length: int = 480, transliterate: bool = False) -> str:
    """
    Sanitize text for LCD display with UTF-8 support.
    
    Args:
        text: Input text (UTF-8)
        max_length: Maximum length in characters
        transliterate: If True, convert Cyrillic to Latin (legacy mode)
    
    Returns:
        UTF-8 text ready for LCD display
    """
    # Truncate
    text = text[:max_length]
    
    # Transliterate if requested (legacy mode)
    if transliterate:
        text = transliterate_cyrillic(text)
        # Keep only printable ASCII
        text = ''.join(ch if 32 <= ord(ch) < 127 else ' ' for ch in text)
        return text
    
    # Keep UTF-8 as-is, just filter out control characters
    # Allow: printable ASCII, Cyrillic, common symbols, emoji
    result = []
    for ch in text:
        code = ord(ch)
        # ASCII printable
        if 32 <= code <= 126:
            result.append(ch)
        # Extended Unicode (Cyrillic, emoji, etc.)
        elif code >= 0x400:
            result.append(ch)
        # Replace control chars with space
        else:
            result.append(' ')
    
    return ''.join(result)
