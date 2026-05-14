#include "negentropy.h"
#include "negentropy/storage/Vector.h"
#include "negentropy/types.h"

// INCOMPLETE

int main() {
    negentropy::storage::Vector storage1;
    negentropy::storage::Vector storage2;

    negentropy::Item item1(100, "yes");
    negentropy::Item item2(100, "no");
    negentropy::Item item3(100, "maybe");

    storage1.insertItem(item1);
    storage1.insertItem(item2);

    storage1.seal();

    storage2.insertItem(item2);
    storage2.insertItem(item3);

    storage2.seal();

    auto ne = Negentropy<negentropy::storage::Vector>(storage1, 50'000);

    std::string msg = ne.initiate();

    while (true) {
        std::string response = queryServer(msg);

        std::vector<std::string> have, need;
        std::optional<std::string> newMsg = ne.reconcile(response, have, need);

        // handle have/need (there may be duplicates from previous calls to reconcile())

        if (!newMsg) break; // done
        else std::swap(msg, *newMsg);
    }

    return 0;
}
