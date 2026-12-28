// Language button, as in ProsperoMgr's header: the current language's flag; Cross opens the list
// (flag, native name, a check on the current one) in a layer over the page. O closes it.
import {useState} from 'react';
import {AnimatePresence, FocusScope, Image, Path, Svg, Text, View, motion, useFocus} from '@ps5-react/core';
import {LOCALES, useI18n} from './i18n.jsx';
import {FocusText} from './ui.jsx';

function Flag({source}) {
  return <Image source={source} style={{width: 36, height: 27}} className="rounded-sm" />;
}

function Check() {
  return (
    <Svg width={26} height={26} viewBox="0 0 24 24">
      <Path d="M5 13 L9 17 L19 7" stroke="#4cc9f0" strokeWidth={2.6} fill="none" strokeLinecap="round" strokeLinejoin="round" />
    </Svg>
  );
}

export function LanguagePicker() {
  const {locale, setLocale, t} = useI18n();
  const [open, setOpen] = useState(false);
  const {focus} = useFocus();
  const current = LOCALES.find(l => l.id === locale) || LOCALES[0];
  const close = () => { setOpen(false); focus('lang'); return true; };
  return (
    <View style={{position: 'relative', zIndex: open ? 60 : 0}}>
      <View focusKey="lang" onPress={() => setOpen(!open)}
        className="flex-row items-center px-4 py-3 rounded-full border-2 border-line bg-surface focused:border-accent-hi">
        <Flag source={current.flag} />
      </View>
      <AnimatePresence>
        {open ? (
          <motion.View key="languages" style={{position: 'absolute', top: '100%', right: 0, width: 420, marginTop: 9, zIndex: 60}}
            className="p-2 gap-1 rounded-xl border-2 border-line bg-surface"
            initial={{opacity: 0, y: -6}} animate={{opacity: 1, y: 0}}
            exit={{opacity: 0, y: -4, transition: {type: 'tween', duration: 0.1}}}
            transition={{type: 'tween', duration: 0.18}}>
            <Text className="font-exo text-xs text-subtle px-4 py-2">{t('language.select')}</Text>
            <FocusScope trap onBack={close}>
              {LOCALES.map(l => (
                <View key={l.id} focusKey={`lang:${l.id}`} autoFocus={l.id === locale} selected={l.id === locale}
                  onPress={() => { setLocale(l.id); close(); }}
                  className="flex-row items-center gap-4 px-4 py-3 rounded-lg border-2 border-transparent focused:bg-surface-3 focused:border-accent-hi">
                  <Flag source={l.flag} />
                  <View className="flex-1">
                    <FocusText className={`font-exo text-base ${l.id === locale ? 'text-accent-hi' : 'text-muted'}`}>{l.name}</FocusText>
                  </View>
                  {l.id === locale ? <Check /> : null}
                </View>
              ))}
            </FocusScope>
          </motion.View>
        ) : null}
      </AnimatePresence>
    </View>
  );
}
