#include "CommandParser.h"
#include "ConsoleText.h"
#include <utility>

bool CommandParser::ParseCommandLine(const std::string& commandLine, std::string& commandName, CommandArgs& args)
{
    auto tokens = Tokenize(commandLine);
    if (tokens.empty())
    {
        return false;
    }
    commandName = std::move(tokens.front());
    tokens.erase(tokens.begin());
    args = std::move(tokens);
    return true;
}

std::vector<std::string> CommandParser::Tokenize(const std::string& commandLine)
{
    if (!ConsoleText::ValidLine(commandLine))
    {
        return {};
    }
    std::vector<std::string> tokens;
    std::string current;
    bool inQuotes = false;
    bool started = false;
    for (char c : commandLine)
    {
        if (c == '"')
        {
            inQuotes = !inQuotes;
            started = true;
        }
        else if ((c == ' ' || c == '\t') && !inQuotes)
        {
            if (started)
            {
                tokens.push_back(std::move(current));
                current.clear();
                started = false;
            }
        }
        else if (c == '\t')
        {
            return {};
        }
        else
        {
            current += c;
            started = true;
        }
    }
    if (started)
    {
        tokens.push_back(std::move(current));
    }
    if (inQuotes || tokens.empty() || !ConsoleText::ValidName(tokens.front()))
    {
        return {};
    }
    return tokens;
}
