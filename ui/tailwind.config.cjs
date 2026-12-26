const path = require('path');
module.exports={
  content:[path.join(__dirname,'generated','*.html'),path.join(__dirname,'*.js')],
  theme:{screens:{sm:"520px",md:"768px",lg:"1024px",xl:"1280px","2xl":"1536px"},extend:{
    colors: Object.fromEntries(Object.entries({
      primary:'#00555D','on-primary':'#FFFFFF','primary-container':'#0E6F78','on-primary-container':'#A0EFF9',
      secondary:'#476367','on-secondary':'#FFFFFF','secondary-container':'#C7E5E9','on-secondary-container':'#4B676B',
      error:'#BA1A1A','on-error':'#FFFFFF','error-container':'#FFDAD6',
      background:'#F7FAFA','on-background':'#181C1D',surface:'#F7FAFA','surface-container-lowest':'#FFFFFF','surface-container-low':'#F1F4F4','surface-container':'#EBEEEF','surface-container-high':'#E6E9E9','surface-container-highest':'#E0E3E3','on-surface':'#181C1D','surface-variant':'#DAE4E6','on-surface-variant':'#3F494A',outline:'#6F797A','outline-variant':'#BEC8CA'
    }).map(([k,v])=>['light-'+k,v])),
    borderRadius:{sm:'6px',DEFAULT:'8px',md:'12px',lg:'16px',full:'9999px'},
    spacing:{'gutter-xs':'4px','gutter-sm':'8px','gutter-md':'12px','gutter-lg':'16px','gutter-xl':'24px',section:'24px','page-margin':'32px'},
    fontFamily:{headline:['Red Hat Display','Segoe UI','sans-serif'],body:['Instrument Sans','Segoe UI','sans-serif'],title:['Instrument Sans','Segoe UI','sans-serif'],label:['Instrument Sans','Segoe UI','sans-serif'],mono:['Source Code Pro','Consolas','monospace']},
    fontSize:{'headline-lg':['24px',{lineHeight:'32px',letterSpacing:'-0.25px',fontWeight:'700'}],'headline-md':['18px',{lineHeight:'24px',fontWeight:'600'}],'title-md':['15px',{lineHeight:'20px',fontWeight:'600'}],'body-md':['14px',{lineHeight:'20px',fontWeight:'400'}],'body-sm':['12px',{lineHeight:'16px',fontWeight:'400'}],'label-lg':['14px',{lineHeight:'20px',fontWeight:'600'}],'label-md':['13px',{lineHeight:'18px',fontWeight:'500'}],'label-sm':['12px',{lineHeight:'16px',fontWeight:'500'}],'mono-md':['13px',{lineHeight:'18px',fontWeight:'500'}]},
    transitionDuration:{'state-change':'120ms'},transitionTimingFunction:{'state-change':'ease-out'}
  }},
  plugins:[require('@tailwindcss/forms'),require('@tailwindcss/container-queries')]
};
