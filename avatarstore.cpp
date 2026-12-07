#include "avatarstore.h"
#include <QApplication>
#include <QBuffer>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QTextDocument>

AvatarStore::AvatarStore(QObject* parent):QObject(parent){}
AvatarStore* AvatarStore::instance(){static auto* store=new AvatarStore(qApp);return store;}
void AvatarStore::reset(bool enabled){profiles.clear();requested.clear();active=enabled;emit changed({});}
void AvatarStore::enable(){active=true;for(const auto& users:documents)for(const auto& user:users)ensure(user);}
void AvatarStore::ensure(const QString& user){if(!active||user.isEmpty()||user.startsWith('@')||requested.contains(user)||requested.size()>=512)return;requested.insert(user);emit needed(user);}
void AvatarStore::receive(const QJsonObject& value){
 QJsonArray rows=value.value("profiles").toArray();if(value.contains("profile"))rows.append(value.value("profile"));
 for(const auto& entry:rows){const auto row=entry.toObject();const QString user=row.value("user").toString(),avatar=row.value("avatar").toString();if(user.isEmpty()||user.size()>128||avatar.size()>65540||profiles.size()>=512)continue;
  if(!avatar.isEmpty()&&!avatar.startsWith("preset:")&&!avatar.startsWith("png:"))continue;
  if(profiles.value(user)==avatar&&profiles.contains(user))continue;profiles[user]=avatar;emit changed(user);
 }
}
QImage AvatarStore::preset(int index,int size){
 static const QColor backgrounds[]={QColor("#527dd4"),QColor("#9d68c7"),QColor("#2b9b93"),QColor("#d68a49"),QColor("#b85b81"),QColor("#577b9a")};
 index=qBound(0,index,5);QImage picture(size,size,QImage::Format_ARGB32_Premultiplied);picture.fill(Qt::transparent);QPainter painter(&picture);painter.setRenderHint(QPainter::Antialiasing);painter.scale(size/96.0,size/96.0);
 painter.setPen(Qt::NoPen);painter.setBrush(backgrounds[index]);painter.drawEllipse(QRectF(0,0,96,96));
 painter.setBrush(QColor("#e7efff"));
 if(index==1||index==4){painter.drawEllipse(QRectF(16,20,22,26));painter.drawEllipse(QRectF(58,20,22,26));}
 if(index==2||index==3){QPolygonF left;left<<QPointF(20,40)<<QPointF(20,12)<<QPointF(42,30);painter.drawPolygon(left);QPolygonF right;right<<QPointF(54,30)<<QPointF(76,12)<<QPointF(76,40);painter.drawPolygon(right);}
 if(index==5){painter.setPen(QPen(QColor("#e7efff"),5));painter.drawLine(QPointF(48,14),QPointF(48,26));painter.setPen(Qt::NoPen);painter.drawEllipse(QRectF(43,7,10,10));}
 painter.drawRoundedRect(QRectF(21,27,54,49),index==5?12:25,index==5?12:25);
 painter.setBrush(QColor("#273956"));painter.drawEllipse(QRectF(33,43,6,8));painter.drawEllipse(QRectF(57,43,6,8));
 painter.setPen(QPen(QColor("#273956"),2.5,Qt::SolidLine,Qt::RoundCap));painter.drawArc(QRectF(39,51,18,14),200*16,140*16);return picture;
}
QImage AvatarStore::image(const QString& user,int size){
 ensure(user);const QString avatar=profiles.value(user);QImage source;
 if(avatar.startsWith("png:")){
  const auto bytes=QByteArray::fromBase64(avatar.mid(4).toLatin1());QBuffer buffer;buffer.setData(bytes);buffer.open(QIODevice::ReadOnly);QImageReader reader(&buffer,"PNG");if(reader.size()==QSize(96,96)&&bytes.size()<=48*1024)source=reader.read();
 }
 if(source.isNull()){const auto digest=QCryptographicHash::hash(user.toUtf8(),QCryptographicHash::Sha256);int index=static_cast<unsigned char>(digest[0])%6;if(avatar.size()==8&&avatar.startsWith("preset:")&&avatar.back()>='0'&&avatar.back()<='5')index=avatar.back().digitValue();source=preset(index,96);}
 QImage result(size,size,QImage::Format_ARGB32_Premultiplied);result.fill(Qt::transparent);QPainter painter(&result);painter.setRenderHint(QPainter::Antialiasing);painter.setRenderHint(QPainter::SmoothPixmapTransform);QPainterPath clip;clip.addEllipse(QRectF(0,0,size,size));painter.setClipPath(clip);painter.drawImage(QRect(0,0,size,size),source);return result;
}
QIcon AvatarStore::icon(const QString& user,int size){return QIcon(QPixmap::fromImage(image(user,size*2)));}
QString AvatarStore::html(QTextDocument* document,const QString& user,int size){
 if(!document)return {};size=qBound(16,size,64);
 if(!documents.contains(document)){
  documents[document]={};connect(document,&QObject::destroyed,this,[this,document]{documents.remove(document);});
  connect(this,&AvatarStore::changed,document,[this,document](const QString& changedUser){for(const auto& key:documents.value(document)){const int split=key.lastIndexOf('|');const QString identity=key.left(split);if(!changedUser.isEmpty()&&identity!=changedUser)continue;const int edge=key.mid(split+1).toInt();const QUrl url("avatar:"+QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex())+"/"+QString::number(edge));document->addResource(QTextDocument::ImageResource,url,image(identity,edge*2));}document->markContentsDirty(0,document->characterCount());});
 }
 documents[document].insert(user+'|'+QString::number(size));const QString url="avatar:"+QString::fromLatin1(QCryptographicHash::hash(user.toUtf8(),QCryptographicHash::Sha256).toHex())+"/"+QString::number(size);
 document->addResource(QTextDocument::ImageResource,QUrl(url),image(user,size*2));return QString("<img src='%1' width='%2' height='%2' style='vertical-align:middle'> ").arg(url).arg(size);
}
QString AvatarStore::photo(const QString& filename,QString* error){
 if(error)error->clear();QImageReader reader(filename);reader.setAutoTransform(true);const auto dimensions=reader.size();
 if(QFileInfo(filename).size()>20*1024*1024||dimensions.isEmpty()||dimensions.width()>4096||dimensions.height()>4096){if(error)*error=QStringLiteral("请选择不超过20MB、边长不超过4096像素的图片。");return {};}
 reader.setScaledSize(dimensions.scaled(512,512,Qt::KeepAspectRatio));const auto picture=reader.read();if(picture.isNull()){if(error)*error=QStringLiteral("图片无法读取，请选择有效的PNG或JPEG文件。");return {};}
 const int edge=qMin(picture.width(),picture.height());const auto cropped=picture.copy((picture.width()-edge)/2,(picture.height()-edge)/2,edge,edge).scaled(96,96,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
 QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);if(!cropped.save(&buffer,"PNG")||bytes.size()>48*1024){if(error)*error=QStringLiteral("头像处理失败，请换一张图片。");return {};}
 return "png:"+QString::fromLatin1(bytes.toBase64());
}
