#include "hosts/pocketbook/page_keys.h"
#include "hosts/pocketbook/qpa/keys.h"

int main()
{
    using kobalt::pocketbook::remotePageDirection;
    using pocketbook::qtKey;
    if (qtKey(IV_KEY_PLUS) != Qt::Key_VolumeUp || qtKey(IV_KEY_MINUS) != Qt::Key_VolumeDown)
        qFatal("Volume keys must retain their identity");
    for (int key : { IV_KEY_PLUS, IV_KEY_UP, IV_KEY_LEFT })
        if (remotePageDirection(qtKey(key)) != -1)
            qFatal("Expected a previous page turn");
    for (int key : { IV_KEY_MINUS, IV_KEY_DOWN, IV_KEY_RIGHT })
        if (remotePageDirection(qtKey(key)) != 1)
            qFatal("Expected a next page turn");
    for (int key : { IV_KEY_PREV, IV_KEY_NEXT, IV_KEY_PREV2, IV_KEY_NEXT2, IV_KEY_OK, 0 })
        if (remotePageDirection(qtKey(key)) != 0)
            qFatal("Only remote navigation keys should turn pages directly");
}
