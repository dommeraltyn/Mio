#ifndef GAME_CLIENT_COMPONENTS_MIO_CHAT_SIMILARITY_H
#define GAME_CLIENT_COMPONENTS_MIO_CHAT_SIMILARITY_H
#include <base/str.h>
#include <algorithm>
#include <vector>
namespace MioChat
{
inline bool Similar(const char *a, const char *b)
{
    std::vector<int> A, B;
    while(*a && A.size() < 256) A.push_back(str_utf8_decode(&a));
    while(*b && B.size() < 256) B.push_back(str_utf8_decode(&b));
    if(A == B) return true;
    const int Limit = std::max(A.size(), B.size()) / 10;
    if(std::abs(int(A.size()) - int(B.size())) > Limit) return false;
    std::vector<int> Row(B.size() + 1);
    for(size_t j = 0; j < Row.size(); ++j) Row[j] = j;
    for(size_t i = 0; i < A.size(); ++i)
    {
        int Diagonal = Row[0]; Row[0] = i + 1;
        for(size_t j = 0; j < B.size(); ++j)
        {
            const int Old = Row[j + 1];
            Row[j + 1] = std::min({Row[j] + 1, Old + 1, Diagonal + (A[i] != B[j])});
            Diagonal = Old;
        }
        if(*std::min_element(Row.begin(), Row.end()) > Limit) return false;
    }
    return Row.back() <= Limit;
}
}
#endif
