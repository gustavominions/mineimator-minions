#include <QByteArray>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QtGlobal>
#include <cassert>
#include <cstdio>
#include <cstring>

static QJsonDocument parse(const QByteArray& bytes, QJsonParseError& error)
{
	return QJsonDocument::fromJson(QString::fromUtf8(bytes).toUtf8(), &error);
}

int main()
{
	assert(std::strcmp(qVersion(), "5.15.19") == 0);
	const QByteArray object = R"({"format":39,"project":{"name":"formatted"},"markers":[{"id":"cue","position":7}]})";
	const QByteArray array = R"([{"id":"cue"},1,true,null,"text"])";
	QJsonParseError error{};
	const auto expectedObject = parse(object, error);
	assert(error.error == QJsonParseError::NoError && expectedObject.isObject());
	const auto expectedArray = parse(array, error);
	assert(error.error == QJsonParseError::NoError && expectedArray.isArray());
	for (const QByteArray& prefix : {QByteArray(" "), QByteArray("\t"), QByteArray("\r\n\t  "), QByteArray("\n\r  \t")})
	{
		const auto formattedObject = prefix + object + "\r\n\t";
		const auto formattedArray = prefix + array + "\r\n\t";
		assert(!formattedObject.startsWith('{') && !formattedArray.startsWith('['));
		const auto parsedObject = parse(formattedObject, error);
		assert(error.error == QJsonParseError::NoError && parsedObject == expectedObject);
		const auto parsedArray = parse(formattedArray, error);
		assert(error.error == QJsonParseError::NoError && parsedArray == expectedArray);
	}
	for (const QByteArray& invalid : {QByteArray(), QByteArray("\r\n\t  "), QByteArray("\r\n{"),
		QByteArray("\t[1,]"), QByteArray(" true "), QByteArray("null"), QByteArray(" 12.5"), QByteArray("\"text\""),
		QByteArray("{} extra"), QByteArray("[] {}")})
	{
		assert(parse(invalid, error).isNull() && error.error != QJsonParseError::NoError);
	}
	std::puts("native pinned Qt JSON contract accepts formatted roots and rejects invalid or scalar documents");
}
