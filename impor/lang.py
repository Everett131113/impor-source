# -*- coding: utf-8 -*-
"""Interface language resolution (English-first policy, v5.17.x).

Rules
-----
* Default is English. A fresh install, a CI runner and a foreign user all get
  English without setting anything.
* `IMPOR_LANG=zh` (or `zh_cn`, `zh_tw`, `cn`) switches the human-facing layer
  back to Chinese. Code, keywords, error codes and file formats never change.
* `--lang <code>` on the CLI is equivalent to setting IMPOR_LANG for this run.

This module must stay dependency-free: lexer/parser/errors import it, and it
must never import back into the language core.
"""

import os

EN = "en"
ZH = "zh"

SUPPORTED = (EN, ZH)

_ALIASES = {
    "": EN,
    "en": EN,
    "en_us": EN,
    "en-gb": EN,
    "english": EN,
    "zh": ZH,
    "zh_cn": ZH,
    "zh-cn": ZH,
    "zh_tw": ZH,
    "zh-tw": ZH,
    "cn": ZH,
    "chinese": ZH,
    "中文": ZH,
}

# Process-wide override (set by --lang / editor settings). None = follow env.
_override = None


def normalize(value):
    """Map a user-supplied language tag to a supported code (unknown -> en)."""
    key = str(value or "").strip().lower().replace(" ", "")
    return _ALIASES.get(key, EN)


def current():
    """Currently active interface language: 'en' or 'zh'."""
    if _override is not None:
        return _override
    return normalize(os.environ.get("IMPOR_LANG", ""))


def set_language(value):
    """Pin the interface language for this process; returns the resolved code."""
    global _override
    _override = normalize(value)
    os.environ["IMPOR_LANG"] = _override
    return _override


def is_en():
    return current() == EN


def is_zh():
    return current() == ZH
