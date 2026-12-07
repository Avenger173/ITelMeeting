#include "assistanttext.h"
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>

QString AssistantText::normalize(QString text)
{
 text.replace("\r\n","\n");text.replace('\r','\n');
 if(!text.contains('\n')&&text.count("\\n")>=2&&!text.contains("```")&&!QRegularExpression("[A-Za-z]:[\\\\/]").match(text).hasMatch()){
  const QStringList pieces=text.split('`');QStringList normalized;
  for(int index=0;index<pieces.size();++index){QString value=pieces[index];if(index%2==0){value.replace("\\r\\n","\n");value.replace("\\n","\n");}normalized.append(value);}
  text=normalized.join('`');
 }
 return text;
}
QString AssistantText::markdown(const QString& text)
{
 AssistantDocument document;document.setMarkdown(normalize(text),QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)|QTextDocument::MarkdownNoHTML);
 QList<int> images;
 for(auto block=document.begin();block.isValid();block=block.next())for(auto fragment=block.begin();!fragment.atEnd();++fragment)if(fragment.fragment().charFormat().isImageFormat())images.prepend(fragment.fragment().position());
 for(int position:images){QTextCursor cursor(&document);cursor.setPosition(position);cursor.movePosition(QTextCursor::NextCharacter,QTextCursor::KeepAnchor);cursor.insertText(QStringLiteral("[图片未加载]"));}
 const QString html=document.toHtml();const int start=html.indexOf('>',html.indexOf("<body"))+1;return html.mid(start,html.lastIndexOf("</body>")-start);
}
