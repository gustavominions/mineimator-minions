#include "Mcp/KeyframeBatch.hpp"

#include <cassert>
#include <limits>

using namespace CppProject;

int main()
{
	QVector<KeyframeInput> frames;
	QJsonObject first{{"frame", 10}, {"values", QJsonObject{{"POS_X", 12}, {"POS_Y", 6}}}};
	QJsonObject second{{"frame", 0}, {"values", QJsonObject{{"TEXT", "literal #abcdef"}}}};
	QJsonObject third{{"frame", 20}};
	assert(ReadKeyframeBatch(QJsonArray{first, second, third}, frames).isEmpty());
	assert(frames.size() == 3);
	assert(frames[0].frame == 10 && frames[0].values.size() == 2);
	assert(frames[0].values["POS_X"].toInt() == 12);
	assert(frames[1].frame == 0 && frames[1].values["TEXT"].toString() == "literal #abcdef");
	assert(frames[2].frame == 20 && frames[2].values.isEmpty());

	assert(!ReadKeyframeBatch(QJsonArray{first, first}, frames).isEmpty());
	assert(frames.size() == 3 && frames[0].frame == 10);
	assert(!ReadKeyframeBatch(QJsonArray{first, QJsonObject{{"frame", -1}}}, frames).isEmpty());
	assert(!ReadKeyframeBatch(QJsonArray{QJsonObject{{"frame", 1.5}}}, frames).isEmpty());
	assert(!ReadKeyframeBatch(QJsonArray{QJsonObject{{"frame", 1}, {"values", 12}}}, frames).isEmpty());
	assert(!ReadKeyframeBatch(QJsonArray{QJsonObject{{"frame", 1}, {"look_at", QJsonArray{0, 0, 0}}}}, frames).isEmpty());
	assert(!ReadKeyframeBatch(QJsonArray{QJsonObject{{"frame", 1}, {"values", QJsonObject{{"POS_X", 1}, {"pos_x", 2}}}}}, frames).isEmpty());
	assert(!ReadKeyframeBatch(QJsonArray{}, frames).isEmpty());
	assert(!ReadKeyframeBatch(QJsonObject{}, frames).isEmpty());
	assert(!ValidKeyframeFrame(std::numeric_limits<double>::infinity()));
	assert(!ValidKeyframeFrame(9007199254740992.0));

	QJsonArray many;
	for (int i = 0; i < MaxKeyframeBatch; ++i)
		many.append(QJsonObject{{"frame", i}});
	assert(ReadKeyframeBatch(many, frames).isEmpty());
	assert(frames.size() == MaxKeyframeBatch);
	many.append(QJsonObject{{"frame", MaxKeyframeBatch}});
	assert(!ReadKeyframeBatch(many, frames).isEmpty());
	assert(frames.size() == MaxKeyframeBatch);

	QVector<double> deletions;
	assert(ReadKeyframeDeleteBatch(QJsonArray{12, 0, 4}, deletions).isEmpty());
	assert(deletions == QVector<double>({12, 0, 4}));
	assert(!ReadKeyframeDeleteBatch(QJsonArray{12, 12}, deletions).isEmpty());
	assert(!ReadKeyframeDeleteBatch(QJsonArray{4, 1.5}, deletions).isEmpty());
	assert(!ReadKeyframeDeleteBatch(QJsonObject{}, deletions).isEmpty());
	assert(deletions == QVector<double>({12, 0, 4}));
	assert(ReadKeyframeDeleteBatch(QJsonArray{}, deletions).isEmpty());
	assert(deletions.isEmpty());
}
