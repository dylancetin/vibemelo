#include "Core/Model/Types.h"
#include "TestKit.h"

using namespace vm;

VM_TEST ("hand-tuned flag defaults to off and is not an edit")
{
    Note n;
    n.srcStart = n.start = 1.0;
    n.srcEnd = n.end = 2.0;
    CHECK (! n.pitchEditedByHand);
    n.pitchEditedByHand = true;
    CHECK (! n.isEdited()); // the flag only records how the pitch was set; it changes nothing audible
    CHECK_NEAR (n.pitch(), n.detectedPitch, 1e-12);
}
