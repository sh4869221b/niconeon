#pragma once

namespace activeqa {
enum class Operation { Insert, Comment, Chunk };
void checkpoint(Operation operation);
} // namespace activeqa
