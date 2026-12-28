// This PS5: what this console is serving to the others (approved in the catalog, and on its allowlist if it has one).
import {useCallback} from 'react';
import {ScrollView, Text, View, VirtualList} from '@ps5-react/core';
import {localIconUrl} from './api.js';
import {Button, Cover, FocusText, bytes, font, kindLabel} from './ui.jsx';
import {useI18n} from './i18n.jsx';

const CARD = 232, CARD_H = 352, GAP = 36;

export function LibraryPage({mine, reload}) {
  const {t, locale} = useI18n();
  const titles = mine?.titles || [];
  const renderItem = useCallback(({item}) => (
    <View focusable style={{width: CARD + 16, height: CARD_H}}
      className="p-2 gap-3 rounded-2xl border-2 border-transparent focused:border-accent-hi focused:bg-surface-2">
      <Cover uri={localIconUrl(item.title)} size={CARD} title={item.title} />
      <FocusText numberOfLines={2} className="font-exo text-sm text-muted">{item.name || item.title}</FocusText>
      <Text className="font-exo text-xs text-subtle">{kindLabel(item.kind, item.format)} · {bytes(item.size)}</Text>
    </View>
  ), [locale]);
  return (
    <View className="flex-1 gap-6">
      <View className="flex-row items-center gap-6">
        <Text style={font.muted}>
          {mine?.error ? mine.error : t('library.shared', {count: titles.length})}
        </Text>
        <Button label={t('common.refresh')} onPress={reload} />
      </View>
      <Text style={font.small}>{t('library.hint')}</Text>
      {titles.length === 0 ? (
        <View className="flex-1 items-center justify-center">
          <Text style={font.heading}>{t('library.none')}</Text>
        </View>
      ) : (
        <ScrollView className="flex-1">
          <VirtualList data={titles} keyExtractor={t => t.title} renderItem={renderItem}
            numColumns={6} itemHeight={CARD_H} rowGap={GAP} columnGap={GAP} />
        </ScrollView>
      )}
    </View>
  );
}
