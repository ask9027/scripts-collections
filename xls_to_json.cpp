#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include <algorithm>

using namespace std;

struct Span {
    size_t start;
    size_t end;
};

void logInfo(const string& msg) { cout << "[INFO] " << msg << endl; }
void logError(const string& msg) { cerr << "[ERROR] " << msg << endl; }
void logSuccess(const string& msg) { cout << "[SUCCESS] " << msg << endl; }

inline void appendCleanAndEscapedJSON(string& out, const char* data, size_t start, size_t end) {
    bool inTag = false;
    bool lastWasSpace = true;
    size_t initialSize = out.size();

    for (size_t i = start; i < end; ++i) {
        char c = data[i];

        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; continue; }
        if (inTag) continue;

        if (c == '&') {
            size_t rem = end - i;
            if (rem >= 5 && data[i+1]=='a' && data[i+2]=='m' && data[i+3]=='p' && data[i+4]==';') {
                c = '&'; i += 4;
            } else if (rem >= 6 && data[i+1]=='n' && data[i+2]=='b' && data[i+3]=='s' && data[i+4]=='p' && data[i+5]==';') {
                c = ' '; i += 5;
            } else if (rem >= 4 && data[i+1]=='l' && data[i+2]=='t' && data[i+3]==';') {
                c = '<'; i += 3;
            } else if (rem >= 4 && data[i+1]=='g' && data[i+2]=='t' && data[i+3]==';') {
                c = '>'; i += 3;
            }
        }

        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!lastWasSpace) {
                out.push_back(' ');
                lastWasSpace = true;
            }
        } else {
            switch (c) {
                case '"':  out.append("\\\"", 2); break;
                case '\\': out.append("\\\\", 2); break;
                case '\b': out.append("\\b", 2);  break;
                case '\f': out.append("\\f", 2);  break;
                case '\n': out.append("\\n", 2);  break;
                case '\r': out.append("\\r", 2);  break;
                case '\t': out.append("\\t", 2);  break;
                default:   out.push_back(c);      break;
            }
            lastWasSpace = false;
        }
    }

    if (out.size() > initialSize && out.back() == ' ') {
        out.pop_back();
    }
}

inline void extractCellSpans(const string& html, size_t rowStart, size_t rowEnd,
                             const char* openTag, size_t openLen,
                             const char* closeTag, size_t closeLen,
                             vector<Span>& spans) {
    spans.clear();
    size_t pos = rowStart;
    while (pos < rowEnd) {
        size_t tagStart = html.find(openTag, pos, openLen);
        if (tagStart == string::npos || tagStart >= rowEnd) break;

        size_t contentStart = html.find('>', tagStart + openLen);
        if (contentStart == string::npos || contentStart >= rowEnd) break;
        contentStart++;

        size_t contentEnd = html.find(closeTag, contentStart, closeLen);
        if (contentEnd == string::npos || contentEnd > rowEnd) break;

        spans.push_back({contentStart, contentEnd});
        pos = contentEnd + closeLen;
    }
}

int main(int argc, char* argv[]) {
    string fullInputPath, fullOutputPath;

    if (argc == 3) {
        fullInputPath = argv[1];
        fullOutputPath = argv[2];
    } else if (argc == 4) {
        string folderPath = argv[1];
        if (!folderPath.empty() && folderPath.back() != '/' && folderPath.back() != '\\') {
            folderPath += "/";
        }
        fullInputPath = folderPath + argv[2];
        fullOutputPath = folderPath + argv[3];
    } else {
        logError("Usage: xls_to_json <input.xls> <output.json>");
        return 1;
    }

    auto totalStart = chrono::high_resolution_clock::now();

    // 1. Fast File Read
    ifstream inFile(fullInputPath, ios::binary | ios::ate);
    if (!inFile.is_open()) {
        logError("File open nahi ho payi: " + fullInputPath);
        return 1;
    }
    streamsize fileSize = inFile.tellg();
    inFile.seekg(0, ios::beg);
    string html(fileSize, '\0');
    if (!inFile.read(&html[0], fileSize)) {
        logError("File read error.");
        return 1;
    }
    inFile.close();

    auto parseStart = chrono::high_resolution_clock::now();

    // 2. Saari rows ke start/end indices ek saath collect karein
    vector<Span> allRows;
    allRows.reserve(500);
    size_t pos = 0;
    while ((pos = html.find("<tr", pos, 3)) != string::npos) {
        size_t rowStart = html.find('>', pos + 3);
        if (rowStart == string::npos) break;
        rowStart++;
        size_t rowEnd = html.find("</tr>", rowStart, 5);
        if (rowEnd == string::npos) break;
        allRows.push_back({rowStart, rowEnd});
        pos = rowEnd + 5;
    }

    if (allRows.size() < 2) {
        logError("Valid table rows nahi mili.");
        return 1;
    }

    // 3. Headers extract karein (Row 0)
    const char* rawHtml = html.data();
    vector<Span> headerSpans;
    extractCellSpans(html, allRows[0].start, allRows[0].end, "<th", 3, "</th>", 5, headerSpans);

    vector<string> preformattedKeys;
    preformattedKeys.reserve(headerSpans.size());
    for (const auto& sp : headerSpans) {
        string keyPrefix = "    \"";
        appendCleanAndEscapedJSON(keyPrefix, rawHtml, sp.start, sp.end);
        keyPrefix.append("\": \"", 4);
        preformattedKeys.push_back(std::move(keyPrefix));
    }

    // 4. Multi-threaded Parallel Parsing (Saare CPU cores par kaam baantein)
    size_t totalDataRows = allRows.size() - 1;
    unsigned int numThreads = std::thread::hardware_concurrency();
    if (numThreads == 0) numThreads = 4;
    if (totalDataRows < numThreads) numThreads = totalDataRows;

    vector<string> threadBuffers(numThreads);
    vector<size_t> threadCounts(numThreads, 0);
    vector<thread> workers;

    size_t chunkSize = (totalDataRows + numThreads - 1) / numThreads;

    for (unsigned int t = 0; t < numThreads; ++t) {
        size_t startIdx = 1 + t * chunkSize;
        size_t endIdx = std::min(allRows.size(), startIdx + chunkSize);
        if (startIdx >= endIdx) break;

        workers.emplace_back([&, t, startIdx, endIdx]() {
            string& localOut = threadBuffers[t];
            localOut.reserve((endIdx - startIdx) * 1800);

            vector<Span> cellSpans;
            cellSpans.reserve(preformattedKeys.size() + 5);
            size_t numCols = preformattedKeys.size();
            size_t localCount = 0;

            for (size_t r = startIdx; r < endIdx; ++r) {
                extractCellSpans(html, allRows[r].start, allRows[r].end, "<td", 3, "</td>", 5, cellSpans);
                if (cellSpans.empty()) continue;

                if (localCount > 0) {
                    localOut.append(",\n", 2);
                }
                localOut.append("  {\n", 4);

                for (size_t j = 0; j < numCols; ++j) {
                    localOut.append(preformattedKeys[j]);
                    if (j < cellSpans.size()) {
                        appendCleanAndEscapedJSON(localOut, rawHtml, cellSpans[j].start, cellSpans[j].end);
                    }
                    if (j < numCols - 1) {
                        localOut.append("\",\n", 3);
                    } else {
                        localOut.append("\"\n", 2);
                    }
                }
                localOut.append("  }", 3);
                localCount++;
            }
            threadCounts[t] = localCount;
        });
    }

    for (auto& w : workers) {
        if (w.joinable()) w.join();
    }

    // 5. Saare threads ke buffers ko ek saath combine karein
    size_t totalRecords = 0;
    size_t totalOutputSize = 5;
    for (unsigned int t = 0; t < numThreads; ++t) {
        totalRecords += threadCounts[t];
        totalOutputSize += threadBuffers[t].size() + 2;
    }

    string finalJson;
    finalJson.reserve(totalOutputSize);
    finalJson.append("[\n", 2);

    bool firstChunk = true;
    for (unsigned int t = 0; t < numThreads; ++t) {
        if (threadCounts[t] == 0) continue;
        if (!firstChunk) {
            finalJson.append(",\n", 2);
        }
        firstChunk = false;
        finalJson.append(threadBuffers[t]);
    }
    finalJson.append("\n]\n", 3);

    auto parseEnd = chrono::high_resolution_clock::now();

    // 6. Fast File Write
    ofstream outFile(fullOutputPath, ios::binary);
    outFile.write(finalJson.data(), finalJson.size());
    outFile.close();

    auto totalEnd = chrono::high_resolution_clock::now();

    chrono::duration<double, milli> parseMs = parseEnd - parseStart;
    chrono::duration<double, milli> totalMs = totalEnd - totalStart;

    logInfo("Threads Used: " + to_string(numThreads) + " | Records: " + to_string(totalRecords));
    logInfo("Pure Parsing Time: " + to_string(parseMs.count()) + " ms");
    logSuccess("Total Time (I/O + Parse): " + to_string(totalMs.count()) + " ms");

    return 0;
}
