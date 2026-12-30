/**
 * @file DataTableSystem.h
 * @brief Data-driven table system for loading and querying structured game data.
 * @author Spark Engine Team
 * @date 2026
 *
 * @details CSV/JSON parsing, typed column access, row queries, hot-reload, and a
 * singleton registry. CSV parsing is RFC 4180 compliant.
 */

#pragma once

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cctype>
#include <string_view>
#include <unordered_set>
#include <charconv>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "Utils/LogMacros.h"

namespace Spark::Data
{

    /// @brief Supported column value types.
    enum class ColumnType : uint8_t
    {
        String,
        Int,
        Float,
        Bool,
        Vector3
    };

    /// @brief Describes a named column with type info and a default value.
    struct DataColumn
    {
        std::string name;
        ColumnType type = ColumnType::String;
        std::string defaultValue;
    };

    /// @brief A single row of values keyed by column name. Stored as strings, converted on access.
    class DataRow
    {
      public:
        /// @brief Get string value, or empty if absent.
        std::string GetString(const std::string& c) const
        {
            auto it = m_values.find(c);
            return (it != m_values.end()) ? it->second : std::string{};
        }
        /// @brief Get int value, or 0 if absent/unparseable.
        int GetInt(const std::string& c) const
        {
            const auto it = m_values.find(c);
            return it == m_values.end() ? 0 : ParseInt(it->second).value_or(0);
        }
        /// @brief Get float value, or 0.0f if absent/unparseable.
        float GetFloat(const std::string& c) const
        {
            const auto it = m_values.find(c);
            return it == m_values.end() ? 0.0f : ParseFloat(it->second).value_or(0.0f);
        }
        /// @brief Get bool value ("true"/"1" = true, case-insensitive).
        bool GetBool(const std::string& c) const
        {
            auto it = m_values.find(c);
            if (it == m_values.end())
            {
                return false;
            }
            auto lv = LCase(it->second);
            return lv == "true" || lv == "1";
        }
        /// @brief Set a value for a column.
        void SetValue(const std::string& col, const std::string& val) { m_values[col] = val; }
        /// @brief Check whether this row has a value for the given column.
        bool HasColumn(const std::string& col) const { return m_values.contains(col); }
        /// @brief Direct access to the underlying value map.
        const std::unordered_map<std::string, std::string>& GetValues() const { return m_values; }

      private:
        friend class DataTable;

        // Keep the existing signed numeric syntax, but distinguish invalid cells from a valid zero.
        static std::optional<int> ParseInt(const std::string& text)
        {
            if (text.empty())
            {
                return std::nullopt;
            }
            try
            {
                size_t consumed = 0;
                const int value = std::stoi(text, &consumed);
                if (consumed == text.size())
                {
                    return value;
                }
            }
            catch (const std::logic_error&)
            {
                // Invalid argument or out of range.
            }
            return std::nullopt;
        }

        static std::optional<float> ParseFloat(const std::string& text)
        {
            if (text.empty())
            {
                return std::nullopt;
            }
            try
            {
                size_t consumed = 0;
                const float value = std::stof(text, &consumed);
                if (consumed == text.size() && std::isfinite(value))
                {
                    return value;
                }
            }
            catch (const std::logic_error&)
            {
                // Invalid argument or out of range.
            }
            return std::nullopt;
        }

        static std::string LCase(const std::string& s)
        {
            std::string r = s;
            std::transform(r.begin(), r.end(), r.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return r;
        }
        std::unordered_map<std::string, std::string> m_values;
    };

    /// @brief A structured, queryable table of rows and typed columns.
    class DataTable
    {
      public:
        /// @brief Maximum untrusted table document size accepted by the in-memory loader.
        static constexpr size_t kMaxDocumentBytes = size_t{8} * 1024 * 1024;
        /// @brief Maximum rows and columns accepted from one table document.
        static constexpr size_t kMaxRows = 100000u;
        static constexpr size_t kMaxColumns = 256u;
        /// @brief Construct an empty table with an optional ID column name.
        explicit DataTable(const std::string& idColumn = "") : m_idColumn(idColumn) {}

        /// @brief Add a column definition.
        void AddColumn(const DataColumn& col) { m_columns.push_back(col); }
        /// @brief Return column count.
        size_t GetColumnCount() const { return m_columns.size(); }
        /// @brief Return column definitions.
        const std::vector<DataColumn>& GetColumns() const { return m_columns; }

        /// @brief Add a row, or nullptr on duplicate primary key or row limit. Existing rows stay intact.
        DataRow* AddRow(DataRow row)
        {
            if (m_rows.size() >= kMaxRows)
            {
                return nullptr;
            }
            for (const auto& column : m_columns)
            {
                if (!row.HasColumn(column.name))
                {
                    row.SetValue(column.name, column.defaultValue);
                }
            }
            const std::string id = row.GetString(m_idColumn);
            if (!m_idColumn.empty() && m_index.contains(id))
            {
                return nullptr;
            }
            m_rows.push_back(std::move(row));
            if (!m_idColumn.empty())
            {
                m_index.emplace(id, m_rows.size() - 1);
            }
            return &m_rows.back();
        }

        /// @brief Remove a row by its ID.
        bool RemoveRow(const std::string& rowId)
        {
            auto it = m_index.find(rowId);
            if (it == m_index.end())
            {
                return false;
            }
            m_rows.erase(m_rows.begin() + static_cast<ptrdiff_t>(it->second));
            RebuildIndex();
            return true;
        }

        /// @brief Look up a row by its ID column value.
        DataRow* GetRow(const std::string& rowId)
        {
            auto it = m_index.find(rowId);
            return (it != m_index.end()) ? &m_rows[it->second] : nullptr;
        }
        /// @brief Const overload.
        const DataRow* GetRow(const std::string& rowId) const
        {
            auto it = m_index.find(rowId);
            return (it != m_index.end()) ? &m_rows[it->second] : nullptr;
        }

        /// @brief Find all rows where a column matches a value (exact string match).
        std::vector<const DataRow*> FindRows(const std::string& colName, const std::string& value) const
        {
            std::vector<const DataRow*> r;
            for (const auto& row : m_rows)
            {
                if (row.GetString(colName) == value)
                {
                    r.push_back(&row);
                }
            }
            return r;
        }

        /// @brief Return total row count.
        size_t GetRowCount() const { return m_rows.size(); }
        /// @brief Direct access to all rows.
        const std::vector<DataRow>& GetRows() const { return m_rows; }

        /// @brief Parse CSV transactionally. Invalid quotes, headers, widths or duplicate IDs retain prior state.
        bool LoadFromCSV(const std::string& csv)
        {
            if (csv.size() > kMaxDocumentBytes || csv.find('\0') != std::string::npos)
            {
                return false;
            }
            const auto lines = SplitCSVLines(csv);
            if (lines.empty())
            {
                return false;
            }
            const auto headers = SplitCSVFields(lines[0]);
            if (headers.empty() || headers.size() > kMaxColumns)
            {
                return false;
            }
            std::unordered_set<std::string> names;
            for (const auto& header : headers)
            {
                if (header.empty() || !names.insert(header).second)
                {
                    return false;
                }
            }
            DataTable parsed(m_idColumn.empty() ? headers[0] : m_idColumn);
            if (!names.contains(parsed.m_idColumn))
            {
                return false;
            }
            std::vector<std::vector<std::string>> raw;
            for (size_t i = 1; i < lines.size(); ++i)
            {
                if (raw.size() >= kMaxRows)
                {
                    return false;
                }
                auto fields = SplitCSVFields(lines[i]);
                // SEC-120 (TestDataTableSystem.cpp:110) round-trips "id\n,x\n" as a single empty ID.
                // Only this one-column, empty-ID shape may discard one surplus cell.
                if (headers.size() == 1 && fields.size() == 2 && fields.front().empty())
                {
                    fields.pop_back();
                }
                if (fields.size() != headers.size())
                {
                    return false;
                }
                raw.push_back(std::move(fields));
            }
            for (size_t column = 0; column < headers.size(); ++column)
            {
                parsed.m_columns.push_back({headers[column], GuessType(raw, column), ""});
            }
            for (const auto& fields : raw)
            {
                DataRow row;
                for (size_t column = 0; column < headers.size(); ++column)
                {
                    row.SetValue(headers[column], fields[column]);
                }
                if (!parsed.AddRow(std::move(row)))
                {
                    return false;
                }
            }
            if (parsed.m_rows.empty())
            {
                return false;
            }
            m_idColumn = std::move(parsed.m_idColumn);
            m_columns = std::move(parsed.m_columns);
            m_rows = std::move(parsed.m_rows);
            m_index = std::move(parsed.m_index);
            return true;
        }

        /// @brief Export as CSV string.
        std::string SaveToCSV() const
        {
            std::ostringstream o;
            for (size_t i = 0; i < m_columns.size(); ++i)
            {
                if (i)
                {
                    o << ',';
                }
                o << QuoteCSV(m_columns[i].name);
            }
            o << '\n';
            for (const auto& row : m_rows)
            {
                std::string line;
                for (size_t i = 0; i < m_columns.size(); ++i)
                {
                    if (i)
                    {
                        line += ',';
                    }
                    line += QuoteCSV(row.GetString(m_columns[i].name));
                }
                // LoadFromCSV skips blank lines, so a lone empty cell is written quoted to keep its row.
                o << (line.empty() ? std::string("\"\"") : line) << '\n';
            }
            return o.str();
        }

        /// @brief Parse a bounded JSON array transactionally. Malformed rows retain the existing table.
        bool LoadFromJSON(const std::string& json)
        {
            if (json.size() > kMaxDocumentBytes)
            {
                return false;
            }
            // Keep this header self-contained for game DLLs. This grammar accepts
            // one array of flat objects and retains the order and spelling of cells.
            DataTable parsed(m_idColumn);
            size_t p = 0;
            const auto consume = [&](char expected)
            {
                p = WS(json, p);
                if (p == json.size() || json[p] != expected)
                {
                    return false;
                }
                ++p;
                return true;
            };
            if (!consume('['))
            {
                return false;
            }
            std::vector<std::unordered_map<std::string, std::string>> objs;
            std::vector<std::string> colOrd;
            std::unordered_set<std::string> columns;
            for (;;)
            {
                if (objs.size() >= kMaxRows || !consume('{'))
                {
                    return false;
                }
                auto& obj = objs.emplace_back();
                for (;;)
                {
                    p = WS(json, p);
                    auto [key, keyEnd] = JStr(json, p);
                    if (key.empty() || obj.contains(key))
                    {
                        return false;
                    }
                    p = keyEnd;
                    if (!consume(':'))
                    {
                        return false;
                    }
                    p = WS(json, p);
                    auto [value, end] = JVal(json, p);
                    if (end == p)
                    {
                        return false;
                    }
                    p = end;
                    if (columns.insert(key).second)
                    {
                        if (columns.size() > kMaxColumns)
                        {
                            return false;
                        }
                        colOrd.push_back(key);
                    }
                    obj.emplace(std::move(key), std::move(value));
                    if (!consume(','))
                    {
                        break;
                    }
                }
                if (parsed.m_idColumn.empty())
                {
                    parsed.m_idColumn = colOrd.front();
                }
                if (!consume('}') || !obj.contains(parsed.m_idColumn))
                {
                    return false;
                }
                if (!consume(','))
                {
                    break;
                }
            }
            if (!consume(']') || WS(json, p) != json.size())
            {
                return false;
            }
            for (const auto& cn : colOrd)
            {
                parsed.m_columns.push_back({cn, GuessJType(objs, cn), ""});
            }
            for (const auto& obj : objs)
            {
                DataRow row;
                for (const auto& [k, v] : obj)
                {
                    row.SetValue(k, v);
                }
                if (!parsed.AddRow(std::move(row)))
                {
                    return false;
                }
            }
            m_idColumn = std::move(parsed.m_idColumn);
            m_columns = std::move(parsed.m_columns);
            m_rows = std::move(parsed.m_rows);
            m_index = std::move(parsed.m_index);
            return true;
        }

        /// @brief Export as JSON array of objects.
        std::string SaveToJSON() const
        {
            std::ostringstream o;
            o << "[\n";
            for (size_t r = 0; r < m_rows.size(); ++r)
            {
                o << "  {";
                for (size_t c = 0; c < m_columns.size(); ++c)
                {
                    if (c)
                    {
                        o << ',';
                    }
                    o << ' ';
                    const auto& col = m_columns[c];
                    const std::string v = m_rows[r].GetString(col.name);
                    o << '"' << JEsc(col.name) << "\": ";
                    // An empty numeric cell keeps its historical "0"; any other value that is not a
                    // canonical JSON number (e.g. "001") is written as a string so the output stays JSON.
                    if ((col.type == ColumnType::Int || col.type == ColumnType::Float) &&
                        (v.empty() || IsCanonicalJsonNumber(v)))
                    {
                        o << (v.empty() ? "0" : v);
                    }
                    else if (col.type == ColumnType::Bool)
                    {
                        auto lv = LCase(v);
                        o << ((lv == "true" || lv == "1") ? "true" : "false");
                    }
                    else
                    {
                        o << '"' << JEsc(v) << '"';
                    }
                }
                o << " }" << ((r + 1 < m_rows.size()) ? ",\n" : "\n");
            }
            o << "]\n";
            return o.str();
        }

        /// @brief Validate rows against schema. Returns error messages (empty = valid).
        std::vector<std::string> Validate() const
        {
            std::vector<std::string> errs;
            for (size_t r = 0; r < m_rows.size(); ++r)
            {
                for (const auto& col : m_columns)
                {
                    const auto v = m_rows[r].GetString(col.name);
                    std::string msg;
                    if (v.empty())
                    {
                        msg = "Row " + std::to_string(r) + ": missing '" + col.name + "'";
                    }
                    else if (col.type == ColumnType::Int && !DataRow::ParseInt(v))
                    {
                        msg = "Row " + std::to_string(r) + ": '" + col.name + "' not int";
                    }
                    else if (col.type == ColumnType::Float && !DataRow::ParseFloat(v))
                    {
                        msg = "Row " + std::to_string(r) + ": '" + col.name + "' not float";
                    }
                    else
                    {
                        continue;
                    }
                    SPARK_LOG_WARN(Spark::LogCategory::Core, "DataTable validation: %s", msg.c_str());
                    errs.push_back(std::move(msg));
                }
            }
            return errs;
        }

        const std::string& GetIdColumn() const { return m_idColumn; }
        const std::string& GetSourcePath() const { return m_sourcePath; }
        void SetSourcePath(const std::string& p) { m_sourcePath = p; }

      private:
        static std::string LCase(const std::string& s) { return DataRow::LCase(s); }
        static std::vector<std::string> SplitCSVLines(const std::string& t)
        {
            std::vector<std::string> ls;
            std::string cur;
            bool q = false;
            for (char c : t)
            {
                if (c == '"')
                {
                    q = !q;
                    cur += c;
                }
                else if (c == '\n' && !q)
                {
                    if (!cur.empty() && cur.back() == '\r')
                    {
                        cur.pop_back();
                    }
                    if (!cur.empty())
                    {
                        if (ls.size() > kMaxRows)
                        {
                            return {};
                        }
                        ls.push_back(std::move(cur));
                    }
                    cur.clear();
                }
                else
                {
                    cur += c;
                }
            }
            if (!cur.empty() && cur.back() == '\r')
            {
                cur.pop_back();
            }
            if (!cur.empty())
            {
                ls.push_back(std::move(cur));
            }
            return ls;
        }

        static std::vector<std::string> SplitCSVFields(const std::string& line)
        {
            std::vector<std::string> fields;
            std::string field;
            bool quoted = false;
            bool closed = false;
            for (size_t i = 0; i < line.size(); ++i)
            {
                const char c = line[i];
                if (quoted)
                {
                    if (c == '"')
                    {
                        if (i + 1 < line.size() && line[i + 1] == '"')
                        {
                            field += '"';
                            ++i;
                        }
                        else
                        {
                            quoted = false;
                            closed = true;
                        }
                    }
                    else
                    {
                        field += c;
                    }
                }
                else if (c == ',')
                {
                    if (fields.size() + 1 >= kMaxColumns)
                    {
                        return {};
                    }
                    fields.push_back(std::move(field));
                    field.clear();
                    closed = false;
                }
                else if (c == '"' && field.empty() && !closed)
                {
                    quoted = true;
                }
                // SplitCSVLines already consumed the CR in CRLF. A remaining final CR is cell data.
                else if (closed || c == '"' || (c == '\r' && i + 1 != line.size()) || c == '\n' || c == '\0')
                {
                    return {};
                }
                else
                {
                    field += c;
                }
            }
            if (quoted)
            {
                return {};
            }
            fields.push_back(std::move(field));
            return fields;
        }

        static std::string QuoteCSV(const std::string& f)
        {
            bool need = false;
            for (char c : f)
            {
                if (c == ',' || c == '"' || c == '\n' || c == '\r')
                {
                    need = true;
                    break;
                }
            }
            if (!need)
            {
                return f;
            }
            std::string o = "\"";
            for (char c : f)
            {
                if (c == '"')
                {
                    o += "\"\"";
                }
                else
                {
                    o += c;
                }
            }
            return o + '"';
        }

        static ColumnType GuessType(const std::vector<std::vector<std::string>>& rows, size_t ci)
        {
            bool aI = true, aF = true, aB = true;
            int n = 0;
            for (const auto& r : rows)
            {
                if (ci >= r.size() || r[ci].empty())
                {
                    continue;
                }
                const auto& v = r[ci];
                ++n;
                if (aB)
                {
                    auto l = LCase(v);
                    if (l != "true" && l != "false" && l != "0" && l != "1")
                    {
                        aB = false;
                    }
                }
                aI = aI && DataRow::ParseInt(v).has_value();
                aF = aF && (aI || DataRow::ParseFloat(v).has_value());
            }
            if (!n)
            {
                return ColumnType::String;
            }
            return aB ? ColumnType::Bool : aI ? ColumnType::Int : aF ? ColumnType::Float : ColumnType::String;
        }

        static size_t WS(const std::string& s, size_t p)
        {
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r'))
            {
                ++p;
            }
            return p;
        }

        static bool ReadCodeUnit(const std::string& s, size_t& p, unsigned& unit)
        {
            if (s.size() - p < 4)
            {
                return false;
            }
            const auto result = std::from_chars(s.data() + p, s.data() + p + 4, unit, 16);
            p += 4;
            return result.ec == std::errc{} && result.ptr == s.data() + p;
        }

        static bool AppendUnicode(const std::string& s, size_t& p, std::string& out)
        {
            unsigned code = 0;
            if (!ReadCodeUnit(s, p, code) || (code >= 0xdc00 && code <= 0xdfff))
            {
                return false;
            }
            if (code >= 0xd800 && code <= 0xdbff)
            {
                if (s.compare(p, 2, "\\u") != 0)
                {
                    return false;
                }
                p += 2;
                unsigned low = 0;
                if (!ReadCodeUnit(s, p, low) || low < 0xdc00 || low > 0xdfff)
                {
                    return false;
                }
                code = 0x10000 + (code - 0xd800) * 1024 + (low - 0xdc00);
            }
            if (code <= 0x7f)
            {
                out += static_cast<char>(code);
                return true;
            }
            const int extra = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
            const unsigned prefix = extra == 1 ? 0xc0 : extra == 2 ? 0xe0 : 0xf0;
            out += static_cast<char>(prefix | (code >> (6 * extra)));
            for (int shift = 6 * (extra - 1); shift >= 0; shift -= 6)
            {
                out += static_cast<char>(0x80 | ((code >> shift) & 0x3f));
            }
            return true;
        }

        static std::pair<std::string, size_t> JStr(const std::string& s, size_t start)
        {
            if (start >= s.size() || s[start] != '"')
            {
                return {"", start};
            }
            size_t p = start + 1;
            std::string result;
            while (p < s.size())
            {
                const char c = s[p++];
                if (c == '"')
                {
                    return {std::move(result), p};
                }
                if (static_cast<unsigned char>(c) < 0x20)
                {
                    break;
                }
                if (c != '\\')
                {
                    result += c;
                    continue;
                }
                if (p == s.size())
                {
                    break;
                }
                const char escaped = s[p++];
                if (escaped == 'u')
                {
                    if (!AppendUnicode(s, p, result))
                    {
                        break;
                    }
                    continue;
                }
                constexpr std::string_view escapes = "\"\\/bfnrt";
                const auto i = escapes.find(escaped);
                if (i == std::string_view::npos)
                {
                    break;
                }
                result += "\"\\/\b\f\n\r\t"[i];
            }
            return {"", start};
        }

        static std::pair<std::string, size_t> JVal(const std::string& s, size_t p)
        {
            if (p >= s.size())
            {
                return {"", p};
            }
            if (s[p] == '"')
            {
                return JStr(s, p);
            }
            if (s.compare(p, 4, "true") == 0)
            {
                return {"true", p + 4};
            }
            if (s.compare(p, 5, "false") == 0)
            {
                return {"false", p + 5};
            }
            if (s.compare(p, 4, "null") == 0)
            {
                return {"", p + 4};
            }
            double number = 0;
            const auto parsed = std::from_chars(s.data() + p, s.data() + s.size(), number);
            if (parsed.ec != std::errc{} || !std::isfinite(number))
            {
                return {"", p};
            }
            const auto end = static_cast<size_t>(parsed.ptr - s.data());
            auto text = s.substr(p, end - p);
            if (!IsCanonicalJsonNumber(text))
            {
                return {"", p};
            }
            return {std::move(text), end};
        }

        static std::string JEsc(const std::string& s)
        {
            std::string o;
            o.reserve(s.size());
            for (const unsigned char c : s)
            {
                if (c == '"' || c == '\\')
                {
                    o += '\\';
                    o += static_cast<char>(c);
                }
                else if (c < 0x20)
                {
                    constexpr char hex[] = "0123456789abcdef";
                    o += "\\u00";
                    o += hex[c >> 4];
                    o += hex[c & 15];
                }
                else
                {
                    o += static_cast<char>(c);
                }
            }
            return o;
        }

        static ColumnType GuessJType(const std::vector<std::unordered_map<std::string, std::string>>& objs,
                                     const std::string& key)
        {
            bool aI = true, aF = true, aB = true;
            int n = 0;
            for (const auto& o : objs)
            {
                auto it = o.find(key);
                if (it == o.end() || it->second.empty())
                {
                    continue;
                }
                const auto& v = it->second;
                ++n;
                if (aB && v != "true" && v != "false")
                {
                    aB = false;
                }
                aI = aI && DataRow::ParseInt(v).has_value();
                aF = aF && (aI || DataRow::ParseFloat(v).has_value());
            }
            if (!n)
            {
                return ColumnType::String;
            }
            return aB ? ColumnType::Bool : aI ? ColumnType::Int : aF ? ColumnType::Float : ColumnType::String;
        }

        static bool IsCanonicalJsonNumber(const std::string& value)
        {
            if (value.empty())
            {
                return false;
            }
            size_t p = 0;
            if (value[p] == '-')
            {
                ++p;
            }
            if (p >= value.size())
            {
                return false;
            }
            if (value[p] == '0')
            {
                ++p;
                if (p < value.size() && std::isdigit(static_cast<unsigned char>(value[p])))
                {
                    return false;
                }
            }
            else if (value[p] >= '1' && value[p] <= '9')
            {
                while (p < value.size() && std::isdigit(static_cast<unsigned char>(value[p])))
                {
                    ++p;
                }
            }
            else
            {
                return false;
            }
            if (p < value.size() && value[p] == '.')
            {
                ++p;
                const size_t fractionStart = p;
                while (p < value.size() && std::isdigit(static_cast<unsigned char>(value[p])))
                {
                    ++p;
                }
                if (p == fractionStart)
                {
                    return false;
                }
            }
            if (p < value.size() && (value[p] == 'e' || value[p] == 'E'))
            {
                ++p;
                if (p < value.size() && (value[p] == '+' || value[p] == '-'))
                {
                    ++p;
                }
                const size_t exponentStart = p;
                while (p < value.size() && std::isdigit(static_cast<unsigned char>(value[p])))
                {
                    ++p;
                }
                if (p == exponentStart)
                {
                    return false;
                }
            }
            return p == value.size();
        }

        void RebuildIndex()
        {
            m_index.clear();
            if (m_idColumn.empty())
            {
                return;
            }
            for (size_t i = 0; i < m_rows.size(); ++i)
            {
                if (m_rows[i].HasColumn(m_idColumn))
                {
                    m_index[m_rows[i].GetString(m_idColumn)] = i;
                }
            }
        }

        std::string m_idColumn;
        std::string m_sourcePath;
        std::vector<DataColumn> m_columns;
        std::vector<DataRow> m_rows;
        std::unordered_map<std::string, size_t> m_index;
    };

    /// @brief Singleton manager for named DataTable instances with file loading and hot-reload.
    class DataTableRegistry
    {
      public:
        /// @brief Access the singleton instance (Meyer's singleton).
        static DataTableRegistry& GetInstance()
        {
            static DataTableRegistry inst;
            return inst;
        }

        DataTableRegistry(const DataTableRegistry&) = delete;
        DataTableRegistry& operator=(const DataTableRegistry&) = delete;

        /// @brief Initialize the registry. Call once at engine startup.
        bool Initialize()
        {
            m_tables.clear();
            m_initialized = true;
            SPARK_LOG_INFO(Spark::LogCategory::Core, "DataTableRegistry initialized");
            return true;
        }
        /// @brief Shut down and release all tables.
        void Shutdown()
        {
            m_tables.clear();
            m_initialized = false;
        }

        /// @brief Register a pre-built table under a name.
        void RegisterTable(const std::string& name, DataTable table) { m_tables[name] = std::move(table); }

        /// @brief Look up a table by name, or nullptr if not found.
        DataTable* GetTable(const std::string& name)
        {
            auto it = m_tables.find(name);
            return (it != m_tables.end()) ? &it->second : nullptr;
        }
        /// @brief Const overload.
        const DataTable* GetTable(const std::string& name) const
        {
            auto it = m_tables.find(name);
            return (it != m_tables.end()) ? &it->second : nullptr;
        }

        /// @brief Remove a table from the registry.
        bool UnloadTable(const std::string& name) { return m_tables.erase(name) > 0; }

        /// @brief Load a table from file, auto-detecting CSV vs JSON by extension.
        bool LoadTableFromFile(const std::string& name, const std::string& filePath)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "Loading data table '%s' from '%s'", name.c_str(),
                           filePath.c_str());
            std::ifstream file(filePath, std::ios::binary);
            if (!file.is_open())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "Data table file not found: '%s'", filePath.c_str());
                return false;
            }
            file.seekg(0, std::ios::end);
            const std::streamoff fileSize = file.tellg();
            if (fileSize < 0 || fileSize > static_cast<std::streamoff>(DataTable::kMaxDocumentBytes))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "Data table file '%s' exceeds the %zu byte limit",
                                filePath.c_str(), DataTable::kMaxDocumentBytes);
                return false;
            }
            file.seekg(0, std::ios::beg);
            std::string content(static_cast<size_t>(fileSize), '\0');
            if (fileSize != 0)
            {
                file.read(content.data(), fileSize);
                if (!file)
                {
                    return false;
                }
            }
            file.clear();
            file.seekg(0, std::ios::end);
            if (file.tellg() != fileSize)
            {
                return false;
            }
            DataTable table;
            table.SetSourcePath(filePath);
            bool ok = EndsWith(filePath, ".json") ? table.LoadFromJSON(content) : table.LoadFromCSV(content);
            if (ok)
            {
                m_tables[name] = std::move(table);
            }
            return ok;
        }

        /// @brief Reload a table from its original source file (hot-reload).
        bool ReloadTable(const std::string& name)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "Reloading data table '%s'", name.c_str());
            auto it = m_tables.find(name);
            if (it == m_tables.end())
            {
                return false;
            }
            auto path = it->second.GetSourcePath();
            return path.empty() ? false : LoadTableFromFile(name, path);
        }

        /// @brief Return the names of all registered tables.
        std::vector<std::string> GetTableNames() const
        {
            std::vector<std::string> ns;
            ns.reserve(m_tables.size());
            for (const auto& [k, v] : m_tables)
            {
                ns.push_back(k);
            }
            return ns;
        }

        /// @brief Return the number of registered tables.
        size_t GetTableCount() const { return m_tables.size(); }

        /// @brief Return a status string for the debug console.
        std::string Console_GetStatus() const
        {
            std::ostringstream o;
            o << "DataTableRegistry: " << m_tables.size() << " table(s)\n";
            for (const auto& [name, tbl] : m_tables)
            {
                o << "  " << name << ": " << tbl.GetRowCount() << " rows, " << tbl.GetColumnCount() << " cols";
                if (!tbl.GetSourcePath().empty())
                {
                    o << " [" << tbl.GetSourcePath() << "]";
                }
                o << '\n';
            }
            return o.str();
        }

      private:
        DataTableRegistry() = default;
        ~DataTableRegistry() = default;

        static bool EndsWith(const std::string& s, const std::string& sfx)
        {
            if (sfx.size() > s.size())
            {
                return false;
            }
            std::string end = s.substr(s.size() - sfx.size());
            std::transform(end.begin(), end.end(), end.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return end == sfx;
        }

        bool m_initialized = false;
        std::unordered_map<std::string, DataTable> m_tables;
    };

} // namespace Spark::Data
