import json
import re


def parse_content(content):
    if not isinstance(content,str) or not content.strip():
        return None,'empty_output'
    text = content.strip()
    match = re.fullmatch(r'```(?:json)?\s*\n(.*)\n```',text,re.DOTALL|re.IGNORECASE)
    if match:
        text = match[1]
    try:
        return json.loads(text),'ok'
    except ValueError:
        return None,'invalid_json'


def normalize_references(text):
    def expand(match):
        tokens = re.split(r'\s*[,，、;；]\s*',match[1])
        if all(re.fullmatch(r'[CT][1-9][0-9]*',token) for token in tokens):
            return ''.join('['+token+']' for token in tokens)
        return match[0]
    return re.sub(r'\[([CT][0-9][^\]\n]{0,80})\]',expand,text)


def normalize_answer_text(text):
    text=text.replace('\r\n','\n').replace('\r','\n')
    if '\n' not in text and text.count('\\n')>=2 and '```' not in text and not re.search(r'[A-Za-z]:[\\/]',text):
        sections=text.split('`')
        for index in range(0,len(sections),2):
            sections[index]=sections[index].replace('\\r\\n','\n').replace('\\n','\n')
        text='`'.join(sections)
    return text
