// md.cpp
#include "md.h"

#include <cwctype>

namespace rshell::md {

namespace {

bool startsWith(std::wstring_view text, std::wstring_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

std::wstring_view trimView(std::wstring_view text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t' || text.back() == L'\r'))
        text.remove_suffix(1);
    return text;
}

bool isRule(std::wstring_view line) {
    if (line.size() < 3) return false;
    const wchar_t c = line.front();
    if (c != L'-' && c != L'*' && c != L'_') return false;
    for (const wchar_t ch : line) {
        if (ch != c) return false;
    }
    return true;
}

std::vector<std::wstring> splitCells(std::wstring_view line) {
    std::wstring_view body = trimView(line);
    if (!body.empty() && body.front() == L'|') body.remove_prefix(1);
    if (!body.empty() && body.back() == L'|') body.remove_suffix(1);

    std::vector<std::wstring> cells;
    std::wstring current;
    for (const wchar_t ch : body) {
        if (ch == L'|') {
            cells.push_back(std::wstring(trimView(current)));
            current.clear();
        } else {
            current += ch;
        }
    }
    cells.push_back(std::wstring(trimView(current)));
    return cells;
}

bool isTableRow(std::wstring_view line) {
    const std::wstring_view trimmed = trimView(line);
    return !trimmed.empty() && trimmed.front() == L'|';
}

// | --- | :---: | ---: | —— 允许 3 个以上的横线
bool isTableSeparator(std::wstring_view line) {
    if (!isTableRow(line)) return false;
    const std::vector<std::wstring> cells = splitCells(line);
    if (cells.empty()) return false;
    for (const std::wstring& cell : cells) {
        std::wstring_view value = trimView(cell);
        if (!value.empty() && value.front() == L':') value.remove_prefix(1);
        if (!value.empty() && value.back() == L':') value.remove_suffix(1);
        if (value.size() < 3) return false;
        for (const wchar_t ch : value) {
            if (ch != L'-') return false;
        }
    }
    return true;
}

Align alignOf(std::wstring_view cell) {
    const std::wstring_view value = trimView(cell);
    const bool left = !value.empty() && value.front() == L':';
    const bool right = !value.empty() && value.back() == L':';
    if (left && right) return Align::Center;
    if (right) return Align::Right;
    return Align::Left;
}

bool isHeading(std::wstring_view line) {
    if (line.empty() || line.front() != L'#') return false;
    std::size_t level = 0;
    while (level < line.size() && line[level] == L'#' && level < 6) ++level;
    return level < line.size() && line[level] == L' ';
}

bool isOrderedItem(std::wstring_view line) {
    std::size_t digits = 0;
    while (digits < line.size() && iswdigit(line[digits])) ++digits;
    return digits > 0 && digits + 1 < line.size() &&
           (line[digits] == L'.' || line[digits] == L')') && line[digits + 1] == L' ';
}

// 会另起一块的行：段落遇到它就停
bool startsBlock(std::wstring_view line) {
    if (line.empty()) return true;
    if (startsWith(line, L"```")) return true;
    if (isHeading(line)) return true;
    if (isRule(line)) return true;
    if (startsWith(line, L"> ")) return true;
    if (startsWith(line, L"- ") || startsWith(line, L"* ") || startsWith(line, L"+ ")) return true;
    if (isOrderedItem(line)) return true;
    if (isTableRow(line)) return true;
    return false;
}

// 从 from 起找长度正好为 len 的 * 串；长度不同的整串跳过，
// 否则 ** 会被当成两个 * 用掉，嵌套就全乱了。
std::size_t findStarRun(std::wstring_view text, std::size_t from, std::size_t len) {
    for (std::size_t i = from; i < text.size(); ++i) {
        if (text[i] != L'*') continue;
        std::size_t n = 0;
        while (i + n < text.size() && text[i + n] == L'*') ++n;
        if (n == len) return i;
        i += n - 1;
    }
    return std::wstring_view::npos;
}

}  // namespace

std::vector<Run> parseInline(std::wstring_view text) {
    std::vector<Run> runs;
    Run current;
    auto flush = [&]() {
        if (!current.text.empty()) {
            runs.push_back(current);
            current.text.clear();
        }
    };

    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == L'`') {
            const std::size_t close = text.find(L'`', i + 1);
            if (close == std::wstring_view::npos) {
                current.text += L'`';  // 没有闭合：当字面字符，别让整段变代码
                ++i;
                continue;
            }
            flush();
            current.code = true;
            current.text.append(text.substr(i + 1, close - i - 1));
            flush();
            current = Run{};
            i = close + 1;
            continue;
        }

        if (text[i] == L'*') {
            std::size_t len = 0;
            while (i + len < text.size() && text[i + len] == L'*') ++len;
            const std::size_t close = findStarRun(text, i + len, len);
            if (close == std::wstring_view::npos) {
                current.text.append(len, L'*');  // 流式中途的半截 ** 不该把后面全染成粗体
                i += len;
                continue;
            }
            flush();
            const bool bold = len >= 2;
            const bool italic = len == 1;
            for (Run nested : parseInline(text.substr(i + len, close - i - len))) {
                nested.bold = nested.bold || bold;
                nested.italic = nested.italic || italic;
                runs.push_back(std::move(nested));
            }
            i = close + len;
            continue;
        }

        current.text += text[i++];
    }
    flush();
    if (runs.empty()) runs.push_back(Run{});
    return runs;
}

std::vector<Block> parse(std::wstring_view source) {
    std::vector<std::wstring> lines;
    {
        std::size_t start = 0;
        while (start <= source.size()) {
            const std::size_t end = source.find(L'\n', start);
            if (end == std::wstring_view::npos) {
                lines.emplace_back(source.substr(start));
                break;
            }
            lines.emplace_back(source.substr(start, end - start));
            start = end + 1;
        }
    }

    std::vector<Block> blocks;
    std::size_t i = 0;
    while (i < lines.size()) {
        std::wstring_view line = lines[i];
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        const std::wstring_view trimmed = trimView(line);

        if (trimmed.empty()) {
            ++i;
            continue;
        }

        // 代码块
        if (startsWith(trimmed, L"```")) {
            Block block;
            block.kind = BlockKind::Code;
            block.language = std::wstring(trimView(trimmed.substr(3)));
            ++i;
            std::wstring body;
            while (i < lines.size()) {
                std::wstring_view inner = lines[i];
                if (!inner.empty() && inner.back() == L'\r') inner.remove_suffix(1);
                if (startsWith(trimView(inner), L"```")) {
                    ++i;
                    break;
                }
                body += inner;
                body += L'\n';
                ++i;
            }
            if (!body.empty() && body.back() == L'\n') body.pop_back();
            block.text = std::move(body);
            blocks.push_back(std::move(block));
            continue;
        }

        // 表格：当前行是 | 开头，且下一行是分隔行
        if (isTableRow(trimmed) && i + 1 < lines.size()) {
            std::wstring_view next = lines[i + 1];
            if (!next.empty() && next.back() == L'\r') next.remove_suffix(1);
            if (isTableSeparator(next)) {
                Block block;
                block.kind = BlockKind::Table;
                block.table.hasHeader = true;

                const std::vector<std::wstring> headers = splitCells(trimmed);
                for (const std::wstring& cell : splitCells(next))
                    block.table.aligns.push_back(alignOf(cell));
                while (block.table.aligns.size() < headers.size())
                    block.table.aligns.push_back(Align::Left);

                std::vector<TableCell> headerRow;
                for (const std::wstring& cell : headers) {
                    TableCell entry;
                    entry.runs = parseInline(cell);
                    headerRow.push_back(std::move(entry));
                }
                block.table.rows.push_back(std::move(headerRow));

                i += 2;
                while (i < lines.size()) {
                    std::wstring_view row = lines[i];
                    if (!row.empty() && row.back() == L'\r') row.remove_suffix(1);
                    if (!isTableRow(trimView(row))) break;
                    const std::vector<std::wstring> cells = splitCells(trimView(row));
                    std::vector<TableCell> cellsOut;
                    for (std::size_t c = 0; c < headers.size(); ++c) {
                        TableCell entry;
                        entry.runs = parseInline(c < cells.size() ? cells[c] : std::wstring());
                        cellsOut.push_back(std::move(entry));
                    }
                    block.table.rows.push_back(std::move(cellsOut));
                    ++i;
                }
                blocks.push_back(std::move(block));
                continue;
            }
        }

        // 标题
        if (trimmed.front() == L'#') {
            std::size_t level = 0;
            while (level < trimmed.size() && trimmed[level] == L'#' && level < 6) ++level;
            if (level < trimmed.size() && trimmed[level] == L' ') {
                Block block;
                block.kind = BlockKind::Heading;
                block.level = static_cast<int>(level > 3 ? 3 : level);
                block.runs = parseInline(trimView(trimmed.substr(level + 1)));
                blocks.push_back(std::move(block));
                ++i;
                continue;
            }
        }

        // 分隔线（必须在列表之前判断，避免把 --- 当成列表）
        if (isRule(trimmed)) {
            Block block;
            block.kind = BlockKind::Rule;
            blocks.push_back(std::move(block));
            ++i;
            continue;
        }

        // 引用
        if (startsWith(trimmed, L"> ")) {
            Block block;
            block.kind = BlockKind::Quote;
            block.runs = parseInline(trimView(trimmed.substr(2)));
            blocks.push_back(std::move(block));
            ++i;
            continue;
        }

        // 无序列表
        if (startsWith(trimmed, L"- ") || startsWith(trimmed, L"* ") ||
            startsWith(trimmed, L"+ ")) {
            Block block;
            block.kind = BlockKind::Bullet;
            block.runs = parseInline(trimView(trimmed.substr(2)));
            blocks.push_back(std::move(block));
            ++i;
            continue;
        }

        // 有序列表：1. / 1)
        {
            std::size_t digits = 0;
            while (digits < trimmed.size() && iswdigit(trimmed[digits])) ++digits;
            if (digits > 0 && digits + 1 < trimmed.size() &&
                (trimmed[digits] == L'.' || trimmed[digits] == L')') &&
                trimmed[digits + 1] == L' ') {
                Block block;
                block.kind = BlockKind::Ordered;
                block.number = _wtoi(std::wstring(trimmed.substr(0, digits)).c_str());
                block.runs = parseInline(trimView(trimmed.substr(digits + 2)));
                blocks.push_back(std::move(block));
                ++i;
                continue;
            }
        }

        // 普通段落：连续的普通行并成一块。模型自己按列折出来的行是软换行，
        // 一行一块会让每行重新起排、还各带一份块间距，回答看起来非常碎。
        std::wstring merged(trimmed);
        ++i;
        while (i < lines.size()) {
            std::wstring_view nxt = lines[i];
            if (!nxt.empty() && nxt.back() == L'\r') nxt.remove_suffix(1);
            const std::wstring_view next = trimView(nxt);
            if (startsBlock(next)) break;
            merged += L' ';
            merged.append(next);
            ++i;
        }
        Block block;
        block.kind = BlockKind::Paragraph;
        block.runs = parseInline(merged);
        blocks.push_back(std::move(block));
        continue;
    }

    return blocks;
}

}  // namespace rshell::md
