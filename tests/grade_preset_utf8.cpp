#include <QByteArray>
#include <QString>
#include <cassert>
#include <cstdio>

int main()
{
	const QByteArray json("{\"version\":1}");
	const QByteArray bytes = QByteArray("\xef\xbb\xbf", 3) + json;
	assert(QString::fromUtf8(json).toUtf8() == json);
	assert(QString::fromUtf8(bytes).toUtf8() == json && QString::fromUtf8(bytes).toUtf8() != bytes);
	std::puts("native Qt grade UTF8 baseline strips leading BOM in roundtrip");
}
